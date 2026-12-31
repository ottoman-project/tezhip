"""Expectations for the sample gate's captures (tests/samples/samples.py), derived by hand from each
sample's own scene: its vertices, matrices, shaders and the frame's time, as its source states them,
rendered by a small reference rasterizer here (D3D11's rules: pixel centers, clockwise front faces
culled at the back, LESS depth, perspective-correct attributes, round-to-nearest UNORM).

A capture meets its expectation when its pixels match the reference within a small tolerance, but
for a few along edges, where coverage of a pixel center may tip either way."""
import math
import struct
import zlib
from pathlib import Path


class Image:
    def __init__(self, width, height, rgb):
        self.width, self.height, self.rgb = width, height, rgb

    def at(self, x, y):
        k = (y * self.width + x) * 3
        return tuple(self.rgb[k:k + 3])


def read_ppm(path):
    data = path.read_bytes()
    fields, at = [], 0
    while len(fields) < 4:
        while data[at:at + 1].isspace():
            at += 1
        start = at
        while not data[at:at + 1].isspace():
            at += 1
        fields.append(data[start:at])
    assert fields[0] == b"P6" and fields[3] == b"255", path
    width, height = int(fields[1]), int(fields[2])
    return Image(width, height, data[at + 1:at + 1 + width * height * 3])


def compare(a, b, tolerance=2, allowed=0.001):
    """Whether two captures agree: at most `allowed` of the pixels differ by more than `tolerance`."""
    if (a.width, a.height) != (b.width, b.height):
        return f"sizes {a.width}x{a.height} and {b.width}x{b.height}"
    differing, worst = 0, 0
    for k in range(0, len(a.rgb), 3):
        delta = max(abs(a.rgb[k] - b.rgb[k]), abs(a.rgb[k + 1] - b.rgb[k + 1]), abs(a.rgb[k + 2] - b.rgb[k + 2]))
        if delta > tolerance:
            differing += 1
            worst = max(worst, delta)
    if differing > allowed * a.width * a.height:
        return f"{differing} pixels differ by more than {tolerance} (at most {worst})"
    return None


# DirectXMath's row-vector matrices: v' = v * M.
def mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def chain(*matrices):
    result = matrices[0]
    for matrix in matrices[1:]:
        result = mul(result, matrix)
    return result


def transform(v, m):
    return [sum(v[k] * m[k][c] for k in range(4)) for c in range(4)]


def identity():
    return [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]


def rotation_y(a):
    c, s = math.cos(a), math.sin(a)
    return [[c, 0, -s, 0], [0, 1, 0, 0], [s, 0, c, 0], [0, 0, 0, 1]]


def rotation_z(a):
    c, s = math.cos(a), math.sin(a)
    return [[c, s, 0, 0], [-s, c, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]]


def translation(x, y, z):
    return [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [x, y, z, 1]]


def scaling(x, y, z):
    return [[x, 0, 0, 0], [0, y, 0, 0], [0, 0, z, 0], [0, 0, 0, 1]]


def normalize(v):
    length = math.sqrt(sum(c * c for c in v))
    return [c / length for c in v]


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def look_at_lh(eye, at, up):
    z = normalize([a - e for a, e in zip(at, eye)])
    x = normalize(cross(up, z))
    y = cross(z, x)
    return [[x[0], y[0], z[0], 0], [x[1], y[1], z[1], 0], [x[2], y[2], z[2], 0], [-dot(x, eye), -dot(y, eye), -dot(z, eye), 1]]


def perspective_fov_lh(fov, aspect, near, far):
    h = 1 / math.tan(fov / 2)
    w = h / aspect
    q = far / (far - near)
    return [[w, 0, 0, 0], [0, h, 0, 0], [0, 0, q, 1], [0, 0, -q * near, 0]]


MIDNIGHT_BLUE = (0.098039225, 0.098039225, 0.439215720)


class Target:
    """A color target with an optional depth buffer, cleared, drawn into with D3D11's rules."""

    def __init__(self, width, height, clear, depth=True):
        self.width, self.height = width, height
        self.color = [clear] * (width * height)
        self.depth = [1.0] * (width * height) if depth else None

    def draw(self, positions, indices, matrix, shade, pixel_offset=0.0, snap=None, tie=0.0):
        """Indexed triangles: positions in object space, `matrix` to clip space, `shade(index,
        weights, x, y)` the pixel's color from its vertices' perspective-correct weights.
        `pixel_offset`: 0.5 for Direct3D 9, whose pixel centers are whole coordinates (its
        geometry lands half a pixel toward the bottom right of D3D11's). `snap`: the subpixel grid
        (1/snap of a pixel) GPUs round vertices to, for scenes whose edges cross pixel centers; `tie`
        then moves the snapped geometry that much up and left, so centers exactly on an edge fall as
        the top-left rule has them (on top and left edges in, on right and bottom ones out)."""
        clip = [transform([*p, 1.0], matrix) for p in positions]
        screen = []
        for x, y, z, w in clip:
            assert w > 0, "the reference clips nothing"
            sx, sy = (x / w + 1) * 0.5 * self.width + pixel_offset, (1 - y / w) * 0.5 * self.height + pixel_offset
            if snap:
                sx, sy = round(sx * snap) / snap, round(sy * snap) / snap
            screen.append((sx - tie, sy - tie, z / w, 1 / w))
        for k in range(0, len(indices), 3):
            corner = [indices[k], indices[k + 1], indices[k + 2]]
            (x0, y0, z0, q0), (x1, y1, z1, q1), (x2, y2, z2, q2) = (screen[i] for i in corner)
            area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
            if area <= 0:
                continue  # back-facing: counter-clockwise on screen
            left, right = max(0, int(min(x0, x1, x2))), min(self.width - 1, int(max(x0, x1, x2)) + 1)
            top, bottom = max(0, int(min(y0, y1, y2))), min(self.height - 1, int(max(y0, y1, y2)) + 1)
            for py in range(top, bottom + 1):
                cy = py + 0.5
                for px in range(left, right + 1):
                    cx = px + 0.5
                    b0 = ((x1 - cx) * (y2 - cy) - (x2 - cx) * (y1 - cy)) / area
                    b1 = ((x2 - cx) * (y0 - cy) - (x0 - cx) * (y2 - cy)) / area
                    b2 = 1 - b0 - b1
                    if b0 < 0 or b1 < 0 or b2 < 0:
                        continue
                    z = b0 * z0 + b1 * z1 + b2 * z2
                    at = py * self.width + px
                    if self.depth is not None:
                        if not z < self.depth[at]:
                            continue
                        self.depth[at] = z
                    p0, p1, p2 = b0 * q0, b1 * q1, b2 * q2
                    total = p0 + p1 + p2
                    self.color[at] = shade(corner, (p0 / total, p1 / total, p2 / total), cx, cy)

    def image(self):
        rgb = bytearray()
        for color in self.color:
            rgb += bytes(max(0, min(255, int(math.floor(c * 255 + 0.5)))) for c in color[:3])
        return Image(self.width, self.height, rgb)


def interpolate(values, corner, weights):
    return [sum(values[i][c] * w for i, w in zip(corner, weights)) for c in range(len(values[corner[0]]))]


def differences(actual, expected, tolerance, allowed):
    """Problems where `actual` departs from `expected`: more than `allowed` pixels beyond `tolerance`."""
    if (actual.width, actual.height) != (expected.width, expected.height):
        return [f"the capture is {actual.width}x{actual.height}, the scene {expected.width}x{expected.height}"]
    bad, worst, first = 0, 0, None
    for k in range(0, len(actual.rgb), 3):
        delta = max(abs(actual.rgb[k + c] - expected.rgb[k + c]) for c in range(3))
        if delta > tolerance:
            bad += 1
            worst = max(worst, delta)
            if first is None:
                first = (k // 3 % actual.width, k // 3 // actual.width)
    if bad > allowed:
        x, y = first
        return [f"{bad} pixels differ by more than {tolerance} (at most {worst}; allowed {allowed}); the first at ({x}, {y}): "
                f"{actual.at(x, y)}, expected {expected.at(x, y)}"]
    return []


def frame_time(frames):
    """The sample's time at its last frame: the runtime's clock advances 16 ms a frame."""
    return (frames - 1) * 16 / 1000


# Tutorial 04's and 05's cube: positions and vertex colors, and its 12 triangles.
CUBE = [(-1, 1, -1), (1, 1, -1), (1, 1, 1), (-1, 1, 1), (-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1)]
CUBE_COLORS = [(0, 0, 1), (0, 1, 0), (0, 1, 1), (1, 0, 0), (1, 0, 1), (1, 1, 0), (1, 1, 1), (0, 0, 0)]
CUBE_INDICES = [3, 1, 0, 2, 1, 3, 0, 5, 4, 1, 5, 0, 3, 4, 7, 0, 4, 3, 1, 6, 5, 2, 6, 1, 2, 7, 6, 3, 7, 2, 6, 4, 5, 7, 4, 6]
# Tutorial 06's and 07's: four vertices a face, with normals or texture coordinates.
FACE_CUBE = [(-1, 1, -1), (1, 1, -1), (1, 1, 1), (-1, 1, 1), (-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1),
             (-1, -1, 1), (-1, -1, -1), (-1, 1, -1), (-1, 1, 1), (1, -1, 1), (1, -1, -1), (1, 1, -1), (1, 1, 1),
             (-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1), (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]
FACE_NORMALS = [n for n in [(0, 1, 0), (0, -1, 0), (-1, 0, 0), (1, 0, 0), (0, 0, -1), (0, 0, 1)] for _ in range(4)]
FACE_UVS = [(1, 0), (0, 0), (0, 1), (1, 1), (0, 0), (1, 0), (1, 1), (0, 1), (0, 1), (1, 1), (1, 0), (0, 0),
            (1, 1), (0, 1), (0, 0), (1, 0), (0, 1), (1, 1), (1, 0), (0, 0), (1, 1), (0, 1), (0, 0), (1, 0)]
# The Direct3D 10 Tutorial07's: (0, 0), (1, 0), (1, 1), (0, 1) on every face.
FACE_UVS_D3D10 = [(0, 0), (1, 0), (1, 1), (0, 1)] * 6
FACE_INDICES = [3, 1, 0, 2, 1, 3, 6, 4, 5, 7, 4, 6, 11, 9, 8, 10, 9, 11, 14, 12, 13, 15, 12, 14, 19, 17, 16, 18, 17, 19,
                22, 20, 21, 23, 20, 22]


# The Direct3D 10 tutorials draw the D3D11 tutorials' scenes but for their clear color, a near
# plane of 0.1, Tutorial05's eye and field of view, and Tutorial07's texture coordinates.
D3D10_CLEAR = (0.0, 0.125, 0.3)


def triangle_scene(width, height, clear=None):
    """Tutorials 02 and 03: a yellow triangle at (0, .5), (.5, -.5), (-.5, -.5), z .5, no transform."""
    target = Target(width, height, clear or MIDNIGHT_BLUE, depth=False)
    target.draw([(0, 0.5, 0.5), (0.5, -0.5, 0.5), (-0.5, -0.5, 0.5)], [0, 1, 2], identity(), lambda *_: (1, 1, 0),
                snap=256, tie=1 / 1024)  # at some heights the bottom edge runs through pixel centers
    return target.image()


def colored_cubes(width, height, t, orbiting, clear=None, near=0.01, eye=(0, 1, -5), fov=math.pi / 2):
    """Tutorial 04 (one cube turning about y) and 05 (and a small one spinning and orbiting it)."""
    view = look_at_lh(list(eye), [0, 1, 0], [0, 1, 0])
    projection = perspective_fov_lh(fov, width / height, near, 100)
    target = Target(width, height, clear or MIDNIGHT_BLUE, depth=orbiting)
    worlds = [rotation_y(t)]
    if orbiting:
        worlds.append(chain(scaling(0.3, 0.3, 0.3), rotation_z(-t), translation(-4, 0, 0), rotation_y(-t * 2)))
    for world in worlds:
        target.draw(CUBE, CUBE_INDICES, chain(world, view, projection), lambda corner, weights, *_: interpolate(CUBE_COLORS, corner, weights))
    return target.image()


def lit_cube(width, height, t, clear=None, near=0.01):
    """Tutorial 06: a cube lit by two directional lights, one turning, each shown by a small cube."""
    view = look_at_lh([0, 4, -10], [0, 1, 0], [0, 1, 0])
    projection = perspective_fov_lh(math.pi / 4, width / height, near, 100)
    world = rotation_y(t)
    directions = [(-0.577, 0.577, -0.577), tuple(transform([0, 0, -1, 1], rotation_y(-2 * t))[:3])]
    colors = [(0.5, 0.5, 0.5), (0.5, 0, 0)]
    target = Target(width, height, clear or MIDNIGHT_BLUE)

    def lit(corner, weights, *_):
        normal = transform([*FACE_NORMALS[corner[0]], 1], world)[:3]  # a face's normals are equal
        total = [0.0, 0.0, 0.0]
        for direction, color in zip(directions, colors):
            d = dot(direction, normal)
            total = [s + min(1.0, max(0.0, d * c)) for s, c in zip(total, color)]
        return total

    target.draw(FACE_CUBE, FACE_INDICES, chain(world, view, projection), lit)
    for direction, color in zip(directions, colors):
        marker = chain(scaling(0.2, 0.2, 0.2), translation(*(5 * c for c in direction)))
        target.draw(FACE_CUBE, FACE_INDICES, chain(marker, view, projection), lambda *_, color=color: color)
    return target.image()


def read_dds_rgba(path):
    """Tutorial 07's seafloor.dds: an uncompressed DDS of one level whose masks put red in the first
    byte (R8G8B8A8), as RGB rows of floats."""
    data = path.read_bytes()
    height, width = int.from_bytes(data[12:16], "little"), int.from_bytes(data[16:20], "little")
    assert int.from_bytes(data[92:96], "little") == 0xff, "red in the first byte"
    texels = data[128:128 + width * height * 4]
    return width, height, [(texels[k] / 255, texels[k + 1] / 255, texels[k + 2] / 255) for k in range(0, len(texels), 4)]


def bilinear(level, u, v):
    width, height, texels = level
    x, y = u * width - 0.5, v * height - 0.5
    x0, y0 = math.floor(x), math.floor(y)
    fx, fy = x - x0, y - y0
    out = [0.0, 0.0, 0.0]
    for j, wy in ((0, 1 - fy), (1, fy)):
        for i, wx in ((0, 1 - fx), (1, fx)):
            texel = texels[((y0 + j) % height) * width + (x0 + i) % width]  # wrap
            for c in range(3):
                out[c] += texel[c] * wx * wy
    return out


def textured_cube(width, height, t, directory, clear=None, near=0.01, uvs=FACE_UVS):
    """Tutorial 07: a cube turning about y, textured (linear, wrapped) and tinted by a mesh color. The
    texture has one level: the tutorial loads it without a context, so DDSTextureLoader cannot
    generate its mips."""
    view = look_at_lh([0, 3, -6], [0, 1, 0], [0, 1, 0])
    projection = perspective_fov_lh(math.pi / 4, width / height, near, 100)
    world = rotation_y(t)
    tint = ((math.sin(t) + 1) * 0.5, (math.cos(t * 3) + 1) * 0.5, (math.sin(t * 5) + 1) * 0.5)
    texture = read_dds_rgba(directory / "seafloor.dds")
    target = Target(width, height, clear or MIDNIGHT_BLUE)

    def textured(corner, weights, *_):
        u, v = interpolate(uvs, corner, weights)
        return [c * m for c, m in zip(bilinear(texture, u, v), tint)]

    target.draw(FACE_CUBE, FACE_INDICES, chain(world, view, projection), textured)
    return target.image()


def dxvk_compute(width, height):
    """DXVK's d3d11-compute: a compute shader writes the back buffer through a UAV, 0.6 where bit 2 of
    x ^ y is set, else 0.4, opaque."""
    rgb = bytearray()
    for y in range(height):
        for x in range(width):
            v = 153 if (x ^ y) & 4 else 102
            rgb += bytes((v, v, v))
    return Image(width, height, rgb)


def ten_bits(c):
    """A value as an R10G10B10A2_UNORM back buffer stores it."""
    return round(min(1.0, max(0.0, c)) * 1023) / 1023


# DXVK's d3d11-triangle's draws, in order: brightness (nits), then (x, y, first index) of each
# triangle (index 0 an upward triangle, 3 a downward one).
TRIANGLE_DRAWS = [
    (400, [(0, 0, 0)]),
    (200, [(1, 0, 3), (-1, 0, 3), (0, -1, 3)]),
    (100, [(-2, 1, 3), (-1, 1, 0), (0, 1, 3), (1, 1, 0), (2, 1, 3)]),
    (80, [(-4, 1, 3), (-3, 1, 0), (-3, 0, 3), (-2, 0, 0), (-2, -1, 3), (-1, -1, 0), (-1, -2, 3), (0, -2, 0), (0, -3, 3), (1, -2, 3),
          (4, 1, 3), (3, 1, 0), (3, 0, 3), (2, 0, 0), (2, -1, 3), (1, -1, 0)]),
    (60, [(-5, 2, 3), (-4, 2, 0), (-3, 2, 3), (-2, 2, 0), (-1, 2, 3), (0, 2, 0), (1, 2, 3), (2, 2, 0), (3, 2, 3), (4, 2, 0), (5, 2, 3)]),
]
TRIANGLE_VERTICES = [(-0.3, 0.1), (0.5, 0.9), (1.3, 0.1), (-0.3, 0.9), (1.3, 0.9), (0.5, 0.1)]


def dxvk_triangle(width, height):
    """DXVK's d3d11-triangle, in SDR: triangles of brightnesses tone-mapped as its shader does
    (nits / 80, then c / (c + 1), then the 2.2 root), over 0.61 grey, in an R10G10B10A2 buffer."""
    clear = tuple(ten_bits(0.61) for _ in range(3))
    target = Target(width, height, clear, depth=False)
    for nits, triangles in TRIANGLE_DRAWS:
        c = nits / 80
        value = ten_bits((c / (c + 1)) ** (1 / 2.2))
        for x, y, first in triangles:
            corners = [TRIANGLE_VERTICES[first + k] for k in range(3)]
            positions = [(x / 16 + vx / 16, y / 9 + vy / 9, 0.0) for vx, vy in corners]
            target.draw(positions, [0, 1, 2], identity(), lambda *_, value=value: (value, value, value))
    return target.image()


def dxvk_d3d9_triangle(width, height):
    """DXVK's d3d9-triangle: a white triangle, its vertices at w 0.6, over (44, 62, 80); the depth
    test (0 against a cleared 0.5) and the alpha test (255 at most ALPHAREF's 255) pass."""
    clear = (44 / 255, 62 / 255, 80 / 255)
    target = Target(width, height, clear, depth=False)
    positions = [(0.0 / 0.6, 0.5 / 0.6, 0.0), (0.5 / 0.6, -0.5 / 0.6, 0.0), (-0.5 / 0.6, -0.5 / 0.6, 0.0)]
    # Its edges cross Direct3D 9's pixel centers exactly (the bottom one along y 440 at 640x480):
    # vertices snapped as GPUs snap them, then ties broken as the top-left rule breaks them.
    target.draw(positions, [0, 1, 2], identity(), lambda *_: (1.0, 1.0, 1.0), pixel_offset=0.5, snap=256, tie=1 / 4096)
    return target.image()


def dxvk_d3d9_present(width, height, frames):
    """DXVK's d3d9-present: frame k clears the back buffer to the k % 6th color and presents it into the
    k % 7th 64x64 square along the window's top; the rest of the window keeps earlier presents (black
    before any, as Tezhip makes it)."""
    colors = [(1, 0, 0), (0, 1, 0), (0, 0, 1), (0, 1, 1), (1, 1, 0), (1, 0, 1)]
    target = Target(width, height, (0.0, 0.0, 0.0), depth=False)
    for k in range(frames):
        left = (k % 7) * 64
        for y in range(min(64, height)):
            for x in range(left, min(left + 64, width)):
                target.color[y * width + x] = colors[k % 6]
    return target.image()


# Pixels allowed beyond the tolerance: a pixel center on an edge, where coverage may tip either way.
EDGE_PIXELS = 16


# DirectX-Graphics-Samples' D3D12 samples (tests/samples/samples.py): their clear color, and the
# HelloWorld family's triangle, whose vertices scale y by the aspect ratio.
D3D12_CLEAR = (0.0, 0.2, 0.4)


def float32(value):
    return struct.unpack("f", struct.pack("f", value))[0]


def accumulated(step, count):
    """`count` additions of `step` in single precision, as the samples move their offsets a frame."""
    value = 0.0
    for _ in range(count):
        value = float32(value + float32(step))
    return value


def hello_triangle(width, height, offset_x=0.0):
    """HelloTriangle, HelloBundles and HelloFrameBuffering (and HelloConstBuffers, moved by its
    offset): a triangle at (0, .25a), (.25, -.25a), (-.25, -.25a), red, green and blue, clockwise,
    no depth."""
    a = float32(width / height)
    positions = [(offset_x, 0.25 * a, 0.0), (0.25 + offset_x, -0.25 * a, 0.0), (-0.25 + offset_x, -0.25 * a, 0.0)]
    colors = [(1, 0, 0), (0, 1, 0), (0, 0, 1)]
    target = Target(width, height, D3D12_CLEAR, depth=False)
    target.draw(positions, [0, 1, 2], identity(), lambda corner, weights, x, y: interpolate(colors, corner, weights))
    return target.image()


def hello_texture(width, height):
    """HelloTexture: the triangle textured with its generated 256x256 checkerboard of 32-texel cells
    (black where the cell's column and row are both even or both odd), sampled at points."""
    a = float32(width / height)
    positions = [(0.0, 0.25 * a, 0.0), (0.25, -0.25 * a, 0.0), (-0.25, -0.25 * a, 0.0)]
    uvs = [(0.5, 0.0), (1.0, 1.0), (0.0, 1.0)]

    def shade(corner, weights, x, y):
        u, v = interpolate(uvs, corner, weights)
        tx, ty = min(255, max(0, int(math.floor(u * 256))), ), min(255, max(0, int(math.floor(v * 256))))
        return (0.0, 0.0, 0.0) if (tx // 32) % 2 == (ty // 32) % 2 else (1.0, 1.0, 1.0)

    target = Target(width, height, D3D12_CLEAR, depth=False)
    target.draw(positions, [0, 1, 2], identity(), shade)
    return target.image()


def predication_queries(width, height, frames):
    """PredicationQueries: the near quad (red to yellow, alpha .65, blended over the clear color),
    moved .01 a frame, hides the far quad's bounds, so the occlusion query of each frame predicates
    the far quad away in the next (and the first, its result buffer starting at zero)."""
    a = float32(width / height)
    o = accumulated(0.01, frames)
    positions = [(-0.5 + o, -0.35 * a, 0.0), (-0.5 + o, 0.35 * a, 0.0), (0.5 + o, -0.35 * a, 0.0), (0.5 + o, 0.35 * a, 0.0)]
    colors = [(1, 0, 0), (1, 0, 0), (1, 1, 0), (1, 1, 0)]

    def shade(corner, weights, x, y):
        c = interpolate(colors, corner, weights)
        return tuple(0.65 * c[k] + 0.35 * D3D12_CLEAR[k] for k in range(3))

    target = Target(width, height, D3D12_CLEAR, depth=False)
    target.draw(positions, [0, 1, 2, 1, 3, 2], identity(), shade)
    return target.image()


def colors_of(image):
    counts = {}
    for k in range(0, len(image.rgb), 3):
        c = tuple(image.rgb[k:k + 3])
        counts[c] = counts.get(c, 0) + 1
    return counts


def nbody_gravity(image):
    """nBodyGravity's particles (simulated on compute threads, so their frame is not fixed): two
    clusters, left and right of the center, drawn additively in yellow over its clear color."""
    problems = []
    w, h = image.width, image.height
    clear = colors_of(image).get((0, 0, 26), 0)
    if not 0.5 * w * h <= clear <= 0.98 * w * h:
        problems.append(f"the clear color covers {clear} of {w * h} pixels")
    halves = [0, 0]
    for y in range(h):
        for x in range(w):
            r, g, b = image.at(x, y)
            if r >= 200 and g >= 200:
                halves[0 if x < w // 2 else 1] += 1
    if min(halves) < 0.002 * w * h:
        problems.append(f"bright particles left and right of the center: {halves[0]} and {halves[1]} pixels")
    return problems


def meshlet_render(image):
    """MeshletRender's dragon, each meshlet its own color under a light, over the samples' clear
    color: it covers a part of the frame around its center, in many colors."""
    problems = []
    w, h = image.width, image.height
    counts = colors_of(image)
    covered = w * h - counts.get((0, 51, 102), 0)
    if not 0.05 * w * h <= covered <= 0.7 * w * h:
        problems.append(f"the dragon covers {covered} of {w * h} pixels")
    if len(counts) < 200:
        problems.append(f"{len(counts)} colors, too few for the meshlets'")
    if image.at(w // 2, h // 2) == (0, 51, 102):
        problems.append("the center is the clear color")
    return problems


def multithreading(image):
    """Multithreading's room: 1,000 draws of a textured scene lit by three lights, one casting shadows, over a black clear
    that the room hides. The targets' captures agreeing is the finer check."""
    problems = []
    counts = colors_of(image)
    if len(counts) < 20000:
        problems.append(f"{len(counts)} colors, too few for a textured room")
    black = counts.get((0, 0, 0), 0) / sum(counts.values())
    if black > 0.05:
        problems.append(f"{black:.1%} of the pixels are the black clear")
    return problems


def model_viewer(image):
    """MiniEngine's ModelViewer: the Sponza atrium from a gallery, over everything a textured surface, lit by the sun, 128
    small lights and the image-based ambient, tone mapped. Every surface hides the clear, so nearly nothing is black, and the
    hangings are there in their red, green and blue. (Runs differ by a rounding here and there: the engine's threads append a tile's
    lights in any order.)"""
    problems = []
    if (image.width, image.height) != (1920, 1080):
        return [f"the frame is {image.width}x{image.height}, expected 1920x1080"]
    counts = colors_of(image)
    total = sum(counts.values())
    if len(counts) < 50000:
        problems.append(f"{len(counts)} colors, too few for the lit atrium")
    black = counts.get((0, 0, 0), 0) / total
    if black > 0.05:
        problems.append(f"{black:.1%} of the pixels are black")
    for k, name in enumerate(("red", "green", "blue")):
        strong = sum(n for color, n in counts.items() if color[k] > 60 and all(color[k] > 2 * color[j] for j in range(3) if j != k)) / total
        if strong < 0.002:
            problems.append(f"{strong:.2%} of the pixels are the {name} hangings'")
    return problems


def read_png(path):
    """An 8-bit RGB PNG, not interlaced."""
    data, at, packed, width, height = path.read_bytes(), 8, b"", 0, 0
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        chunk = data[at + 8:at + 8 + length]
        at += 12 + length
        if kind == b"IHDR":
            width, height, *form = struct.unpack(">IIBBBBB", chunk)
            assert form == [8, 2, 0, 0, 0], path
        elif kind == b"IDAT":
            packed += chunk
    raw, stride, above, out = zlib.decompress(packed), width * 3, bytes(width * 3), bytearray()
    for y in range(height):
        kind, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a, b, c = row[i - 3] if i >= 3 else 0, above[i], above[i - 3] if i >= 3 else 0
            if kind == 1:
                row[i] = (row[i] + a) & 255
            elif kind == 2:
                row[i] = (row[i] + b) & 255
            elif kind == 3:
                row[i] = (row[i] + (a + b) // 2) & 255
            elif kind == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                row[i] = (row[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out += row
        above = row
    return Image(width, height, bytes(out))


def block(image, left, top, size, step):
    """The mean color of a square, over every `step`-th pixel each way."""
    pixels = [image.at(x, y) for y in range(top, top + size, step) for x in range(left, left + size, step)]
    return [sum(p[k] for p in pixels) / len(pixels) for k in range(3)]


def tiled_lighting(name, image, directory):
    """AMD's TiledLighting11: the Sponza atrium, its lights drawn as sprites and cones over it.

    With shadows, against AMD's own capture of these settings: media/Thumbnail.png, the client area at a quarter under a title bar
    of 14 lines, the GUI at its right and text at its top left. The capture's contrast was raised (as much in every channel, by the
    luma), so ours is too before blocks of 16 of its pixels are compared. With 2,048 lights, that they light the atrium in many
    colors; samples.py holds the two methods, which light alike, against each other."""
    if (image.width, image.height) != (1920, 1080):
        return [f"the frame is {image.width}x{image.height}, expected 1920x1080"]
    problems = []
    if name.endswith("-many"):
        counts = colors_of(image)
        total = sum(counts.values())
        if len(counts) < 50000:
            problems.append(f"{len(counts)} colors, too few for the lit atrium")
        for what, wanted in (("red", (1, 0, 0)), ("green", (0, 1, 0)), ("blue", (0, 0, 1)), ("magenta", (1, 0, 1)), ("yellow", (1, 1, 0))):
            some = sum(n for c, n in counts.items() if min(c[k] for k in range(3) if wanted[k]) > 25 + 1.2 * max(c[k] for k in range(3) if not wanted[k])) / total
            if some < 0.001:
                problems.append(f"{some:.2%} of the pixels are lit {what}")
        return problems
    theirs = read_png(directory.parent / "media/Thumbnail.png")
    apart = {}
    for row in range(1, 16):
        for column in range(3, 25):
            ours = block(image, column * 64, row * 64, 64, 4)
            luma = 0.299 * ours[0] + 0.587 * ours[1] + 0.114 * ours[2]
            other = block(theirs, column * 16, 14 + row * 16, 16, 1)
            apart[column, row] = max(abs(a + min(24, 0.2 * luma) - b) for a, b in zip(ours, other))
    mean, (worst, where) = sum(apart.values()) / len(apart), max((v, k) for k, v in apart.items())
    if mean > 4 or worst > 20:
        problems.append(f"blocks are {mean:.1f} from AMD's capture in the mean and {worst:.1f} at most, at {where[0] * 64}, {where[1] * 64}")
    return problems


def execute_indirect(image):
    """ExecuteIndirect after its triangles have moved in from the left: a compute shader keeps the
    commands of triangles in the middle half, which ExecuteIndirect draws (their root CBVs a
    command) through a scissor of that half. Triangles show inside it, nothing outside."""
    problems = []
    w, h = image.width, image.height
    left, right = int(w / 2 - w / 4), int(w / 2 + w / 4)
    inside = outside = 0
    for y in range(h):
        for x in range(w):
            if image.at(x, y) != (0, 51, 102):
                if left <= x < right:
                    inside += 1
                else:
                    outside += 1
    if outside:
        problems.append(f"{outside} pixels drawn outside the culling scissor")
    if inside < 200:
        problems.append(f"{inside} pixels drawn inside the culling scissor")
    return problems


def imgui_byte(c):
    """A style color's channel as Dear ImGui packs it (IM_F32_TO_INT8_SAT)."""
    return int(min(1.0, max(0.0, c)) * 255.0 + 0.5)


def imgui_over(top, alpha, under):
    """An 8-bit color at 8-bit alpha blended over another, as the DX9 backend blends (SRCALPHA, INVSRCALPHA)."""
    a = imgui_byte(alpha) / 255
    return tuple(t * a + u * (1 - a) for t, u in zip(top, under))


def imgui_dx9(image):
    """Dear ImGui's example_win32_directx9, by properties of its first frames (its windows at ImGui's
    defaults, the dark style): the clear color around the windows; each window's body, title bar
    and border in the style's colors; text from the font atlas in both; the ticked Demo Window box.
    The two targets' captures must also agree (samples.py)."""
    problems = []
    if (image.width, image.height) != (1280, 800):
        return [f"the back buffer is {image.width}x{image.height}, expected 1280x800 (the window's client area at 96 dpi)"]

    def at(x, y):
        k = (y * image.width + x) * 3
        return tuple(image.rgb[k:k + 3])

    def expect(where, x, y, color, tolerance=1):
        got = at(x, y)
        if any(abs(g - round(c)) > tolerance for g, c in zip(got, color)):
            problems.append(f"{where} at ({x}, {y}): {got}, expected {tuple(round(c) for c in color)}")

    # The example clears to D3DCOLOR_RGBA((int)(c * a * 255), ...) of (0.45, 0.55, 0.60, 1.00).
    clear = (int(0.45 * 255), int(0.55 * 255), int(0.60 * 255))
    body = tuple(imgui_byte(0.15) for _ in range(3))  # WindowBg
    border = imgui_over((imgui_byte(0.43), imgui_byte(0.43), imgui_byte(0.50)), 0.50, body)
    # "Hello, world!" at ImGui's default (60, 60), focused (created last); the demo window at
    # (650, 20), 550x680, as ShowDemoWindow places and sizes it.
    for x, y in ((2, 2), (1277, 2), (2, 797), (1277, 797), (300, 500), (59, 150), (649, 300), (1200, 300), (900, 700)):
        expect("the clear color", x, y, clear)
    expect("the Hello window's body", 400, 215, body)
    expect("the demo window's body", 900, 500, body)
    expect("the Hello window's title bar (TitleBgActive)", 300, 70, tuple(imgui_byte(c) for c in (0.16, 0.29, 0.48)))
    expect("the demo window's title bar (TitleBg)", 900, 30, tuple(imgui_byte(0.04) for _ in range(3)))
    for x, y in ((60, 150), (650, 300), (1199, 300), (900, 699)):
        expect("a window border", x, y, border)
    expect("the Demo Window box's check mark", 77, 114, tuple(imgui_byte(c) for c in (0.26, 0.59, 0.98)))
    # Text (white through the font atlas's alpha): ~1,900 and ~2,300 fully lit pixels.
    for where, (x0, y0, x1, y1) in (("the Hello window", (60, 80, 650, 240)), ("the demo window", (651, 40, 1199, 700))):
        lit = sum(1 for y in range(y0, y1) for x in range(x0, x1) if min(at(x, y)) >= 200)
        if lit < 1000:
            problems.append(f"{where} has {lit} text pixels (expected over 1,000)")
    return problems


def check(name, image, frames, directory):
    """Problems with a sample's capture against its scene; empty when it meets it."""
    t = frame_time(frames)
    w, h = image.width, image.height
    if name == "tutorial01":
        expected = Target(w, h, MIDNIGHT_BLUE, depth=False).image()
    elif name in ("tutorial02", "tutorial03"):
        expected = triangle_scene(w, h)
    elif name in ("tutorial04", "tutorial05"):
        expected = colored_cubes(w, h, t, name == "tutorial05")
    elif name == "tutorial06":
        expected = lit_cube(w, h, t)
    elif name == "tutorial07":
        expected = textured_cube(w, h, t, directory)
    elif name == "d3d10-tutorial01":
        expected = Target(w, h, D3D10_CLEAR, depth=False).image()
    elif name in ("d3d10-tutorial02", "d3d10-tutorial03"):
        expected = triangle_scene(w, h, D3D10_CLEAR)
    elif name == "d3d10-tutorial04":
        expected = colored_cubes(w, h, t, False, D3D10_CLEAR, 0.1)
    elif name == "d3d10-tutorial05":
        expected = colored_cubes(w, h, t, True, D3D10_CLEAR, 0.1, (0, 1, -10), math.pi / 4)
    elif name == "d3d10-tutorial06":
        expected = lit_cube(w, h, t, D3D10_CLEAR, 0.1)
    elif name == "d3d10-tutorial07":
        expected = textured_cube(w, h, t, directory, D3D10_CLEAR, 0.1, FACE_UVS_D3D10)
    elif name == "dxvk-compute":
        expected = dxvk_compute(w, h)
    elif name == "dxvk-triangle":
        expected = dxvk_triangle(w, h)
    elif name == "dxvk-d3d9-triangle":
        expected = dxvk_d3d9_triangle(w, h)
    elif name == "dxvk-d3d9-present":
        expected = dxvk_d3d9_present(w, h, frames)
    elif name == "hello-window":
        expected = Target(w, h, D3D12_CLEAR, depth=False).image()
    elif name in ("hello-triangle", "hello-bundles", "hello-framebuffering"):
        expected = hello_triangle(w, h)
    elif name == "hello-constbuffers":
        expected = hello_triangle(w, h, accumulated(0.005, frames))
    elif name == "hello-texture":
        expected = hello_texture(w, h)
    elif name == "predication-queries":
        expected = predication_queries(w, h, frames)
    elif name == "nbody-gravity":
        return nbody_gravity(image)
    elif name == "meshlet-render":
        return meshlet_render(image)
    elif name == "multithreading":
        return multithreading(image)
    elif name == "miniengine-modelviewer":
        return model_viewer(image)
    elif name.startswith("tiledlighting-"):
        return tiled_lighting(name, image, directory)
    elif name == "execute-indirect":
        return execute_indirect(image)
    elif name == "imgui-dx9":
        return imgui_dx9(image)
    else:
        return [f"no expectation for {name}"]
    return differences(image, expected, 2, EDGE_PIXELS)


def check_output(name, output, target="metal"):
    """Problems with a console sample's output on `target`; empty when it shows what Tezhip offers."""
    lines = output.splitlines()
    problems = []

    def expect(text):
        if text not in lines:
            problems.append(f"no line {text!r}")

    def flags_of(format_name):
        """The support flags printed under a format."""
        if f"{format_name}: " not in lines:
            return None
        at = lines.index(f"{format_name}: ") + 1
        flags = []
        while at < len(lines) and lines[at].startswith("  "):
            flags.append(lines[at].strip())
            at += 1
        return flags

    if name == "dxgi-adapters":
        # One adapter, with the output the runtime describes and its 1920x1080 modes.
        expect("Adapter 0:")
        expect(" Output 0:")
        expect("  \\\\.\\DISPLAY1")
        expect("  Coordinates: 0,0:1920x1080")
        expect("  BitsPerColor: 8")
        if "Adapter 1:" in lines:
            problems.append("a second adapter")
        if not any(line.startswith("  1920x1080 @ 60") for line in lines):
            problems.append("no 1920x1080 mode at 60 Hz")
    elif name == "dxvk-formats":
        # Its list's first level Tezhip offers: 11_1 on Metal, the private level reported as 11_0 on
        # host Vulkan.
        expect("Feature level: 11_1" if target == "metal" else "Feature level: 11_0")
        # Formats D3D11 requires at 11_0, with some of their required support; one it need not offer.
        required = {
            "DXGI_FORMAT_R8G8B8A8_UNORM": ["D3D11_FORMAT_SUPPORT_TEXTURE2D", "D3D11_FORMAT_SUPPORT_RENDER_TARGET", "D3D11_FORMAT_SUPPORT_BLENDABLE",
                                           "D3D11_FORMAT_SUPPORT_SHADER_SAMPLE", "D3D11_FORMAT_SUPPORT_MIP_AUTOGEN"],
            "DXGI_FORMAT_D32_FLOAT": ["D3D11_FORMAT_SUPPORT_TEXTURE2D", "D3D11_FORMAT_SUPPORT_DEPTH_STENCIL"],
            "DXGI_FORMAT_BC1_UNORM": ["D3D11_FORMAT_SUPPORT_TEXTURE2D", "D3D11_FORMAT_SUPPORT_SHADER_SAMPLE"],
            "DXGI_FORMAT_R32_UINT": ["D3D11_FORMAT_SUPPORT_BUFFER", "D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW"],
        }
        for format_name, wanted in required.items():
            flags = flags_of(format_name)
            if flags is None:
                problems.append(f"no {format_name}")
                continue
            for flag in wanted:
                if flag not in flags:
                    problems.append(f"{format_name} without {flag}")
    else:
        problems.append(f"no expectation for {name}")
    return problems
