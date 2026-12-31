// Tezhip's emulated doubles in a GL 4.0 core context, against the CPU's doubles bit for bit: the
// arithmetic, comparisons, conversions and functions over pairs of doubles read from a texture (random ones of every
// magnitude, zeros, infinities, NaNs and denormals); uniforms of every double type in and out of blocks, through
// glUniform*d and glGetUniform*; matrices, structures, arrays and functions; and doubles passed between stages.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define W 64
#define PAIRS (W * W)

typedef double GLdouble_;
#define PROC(ret, name, ...) typedef ret (*name##_proc)(__VA_ARGS__); static name##_proc name
PROC(void, glUniform1d, GLint, GLdouble_);
PROC(void, glUniform2d, GLint, GLdouble_, GLdouble_);
PROC(void, glUniform3dv, GLint, GLsizei, const GLdouble_ *);
PROC(void, glUniform4dv, GLint, GLsizei, const GLdouble_ *);
PROC(void, glUniformMatrix2x3dv, GLint, GLsizei, GLboolean, const GLdouble_ *);
PROC(void, glUniformMatrix4dv, GLint, GLsizei, GLboolean, const GLdouble_ *);
PROC(void, glGetUniformdv, GLuint, GLint, GLdouble_ *);

static GLuint program_of(const char *vs_text, const char *fs_text) {
    const char *texts[2] = {vs_text, fs_text};
    GLuint program = glCreateProgram();
    char log[4096] = "";
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint status = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!linked) { fprintf(stderr, "link failed:\n%s\n%s\n", log, fs_text); exit(1); }
    return program;
}

static const char *whole = "#version 400 core\nvoid main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); gl_Position = vec4(p * 4.0 - 1.0, 0, 1); }";

static uint64_t bits_of(double v) { uint64_t b; memcpy(&b, &v, 8); return b; }
static double of_bits(uint64_t b) { double v; memcpy(&v, &b, 8); return v; }
static uint64_t seed = 88172645463325252ull;
static uint64_t next(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }

// A double: any bits, or near 1, or a small integer or its fraction, or one of the special values.
static double some(void) {
    uint64_t r = next();
    static const uint64_t special[] = {0, 1ull << 63, 0x7ff0000000000000ull, 0xfff0000000000000ull, 0x7ff8000000000000ull, 1, 0x000fffffffffffffull,
        0x0010000000000000ull, 0x7fefffffffffffffull, 0x3ff0000000000000ull, 0xbff0000000000000ull, 0x47efffffe0000000ull, 0x36a0000000000000ull};
    switch (next() % 8) {
        case 0: return of_bits(special[r % 13]);
        case 1: case 2: return of_bits(r);
        case 3: return (double)(int32_t)(r % 2001 - 1000) / 2.0;
        case 4: return of_bits((r & 0x800fffffffffffffull) | 0x41d0000000000000ull);
        default: return of_bits((r & 0x803fffffffffffffull) | 0x3fe0000000000000ull);
    }
}

static double a_of[PAIRS], b_of[PAIRS];
static uint32_t got[PAIRS][4];

static void draw(GLuint program) {
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, W, W, GL_RGBA_INTEGER, GL_UNSIGNED_INT, got);
    NO_ERROR();
}
static double wide(int i, int half) { return of_bits(got[i][2 * half] | (uint64_t)got[i][2 * half + 1] << 32); }
static int same(double x, double y) { return bits_of(x) == bits_of(y) || (x != x && y != y); }

#define PAIR "#version 400 core\nuniform usampler2D pairs; out uvec4 color; uniform double one, two;\n"
#define READ "uvec4 t = texelFetch(pairs, ivec2(gl_FragCoord.xy), 0); double a = packDouble2x32(t.xy), b = packDouble2x32(t.zw);\n"

typedef double (*Two)(double, double);
static double add(double a, double b) { return a + b; }
static double sub(double a, double b) { return a - b; }
static double mul(double a, double b) { return a * b; }
static double divide(double a, double b) { return a / b; }
static double root(double a, double b) { return sqrt(a); }
static double truncated(double a, double b) { return trunc(a); }
static double floored(double a, double b) { return floor(a); }
static double ceiled(double a, double b) { return ceil(a); }
static double evened(double a, double b) { return a != a || isinf(a) ? a : rint(a); }
static double absolute(double a, double b) { return fabs(a); }
static double negated(double a, double b) { return -a; }
static double single(double a, double b) { return (double)(float)a; }
static double lesser(double a, double b) { return b < a ? b : a; }
static double greater(double a, double b) { return a < b ? b : a; }
static double compared(double a, double b) { return (a < b) + 2 * (a <= b) + 4 * (a > b) + 8 * (a >= b) + 16 * (a == b) + 32 * (a != b); }
static double classed(double a, double b) { return (a != a) + 2 * (isinf(a) != 0); }

static const struct { const char *text; Two wanted; int finite; } operations[] = {
    {"a + b", add, 0}, {"a - b", sub, 0}, {"a * b", mul, 0}, {"a / b", divide, 0}, {"sqrt(a)", root, 0}, {"trunc(a)", truncated, 0}, {"floor(a)", floored, 1},
    {"ceil(a)", ceiled, 1}, {"roundEven(a)", evened, 1}, {"abs(a)", absolute, 0}, {"-a", negated, 0}, {"double(float(a))", single, 0}, {"min(a, b)", lesser, 0}, {"max(a, b)", greater, 0},
    {"double(int(a < b) + 2 * int(a <= b) + 4 * int(a > b) + 8 * int(a >= b) + 16 * int(a == b) + 32 * int(a != b))", compared, 0},
    {"double(int(isnan(a)) + 2 * int(isinf(a)))", classed, 0},
};

static void arithmetic(void) {
    for (int i = 0; i < PAIRS; i++) { a_of[i] = some(); b_of[i] = next() % 16 ? some() : a_of[i]; }
    uint64_t texels[PAIRS][2];
    for (int i = 0; i < PAIRS; i++) { texels[i][0] = bits_of(a_of[i]); texels[i][1] = bits_of(b_of[i]); }
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, W, W, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const int count = sizeof operations / sizeof operations[0];
    for (int k = 0; k < count; k += 2) {
        char text[2048];
        snprintf(text, sizeof text, PAIR "void main() { " READ "color = uvec4(unpackDouble2x32(%s), unpackDouble2x32(%s)); }", operations[k].text, operations[k + 1].text);
        GLuint program = program_of(whole, text);
        draw(program);
        for (int i = 0; i < PAIRS; i++) {
            for (int half = 0; half < 2; half++) {
                if (operations[k + half].finite && fabs(a_of[i]) > 9e15) continue;     // (an integer already: the function's remainder is NaN for infinities)
                double wanted = operations[k + half].wanted(a_of[i], b_of[i]), have = wide(i, half);
                if (same(wanted, have) || (operations[k + half].finite && wanted == have)) continue;
                fprintf(stderr, "%s of %a (%016llx) and %a (%016llx): %a (%016llx), expected %a (%016llx)\n", operations[k + half].text, a_of[i], (unsigned long long)bits_of(a_of[i]),
                    b_of[i], (unsigned long long)bits_of(b_of[i]), have, (unsigned long long)bits_of(have), wanted, (unsigned long long)bits_of(wanted));
                exit(1);
            }
        }
        glDeleteProgram(program);
    }
    // To and from integers: conversions clamp, as Metal's do.
    GLuint program = program_of(whole, PAIR "void main() { " READ "double i = double(int(t.x)) + double(t.z) * two; color = uvec4(uint(int(a)), uint(b), unpackDouble2x32(i)); }");
    glUseProgram(program);
    glUniform1d(glGetUniformLocation(program, "two"), 2.0);
    draw(program);
    for (int i = 0; i < PAIRS; i++) {
        double a = a_of[i], b = b_of[i];
        if (fabs(a) < 2147483647.0) EXPECT((int32_t)got[i][0] == (int32_t)a);
        if (b > -1.0 && b < 4294967296.0) EXPECT(got[i][1] == (uint32_t)b);
        EXPECT(same(wide(i, 1), (double)(int32_t)(uint32_t)bits_of(a) + 2.0 * (uint32_t)bits_of(b)));
    }
    // Constants fold to what the shader computes.
    program = program_of(whole, PAIR "const double k = (1.0lf / 3.0LF + 7) * -2.5lf; const dvec3 v = dvec3(1, 2.5, 3u) * 2.0lf; const dmat2 m = dmat2(1.5lf); const dvec2 mv = m * v.yz + sqrt(2.0lf);\n"
        "void main() { double r = (one / 3.0lf + 7) * -2.5lf; dvec2 w = dmat2(one * 1.5) * (dvec3(one, 2.5, 3u) * two).yz + sqrt(two);\n"
        "color = uvec4(unpackDouble2x32(k) ^ unpackDouble2x32(r), unpackDouble2x32(mv.x) ^ unpackDouble2x32(w.x)); if (mv != w || w.y != mv[1] || k != r) color.x = 77u; if (gl_FragCoord.x < 1.0) color = uvec4(unpackDouble2x32(k), unpackDouble2x32(mv.y)); }");
    glUseProgram(program);
    glUniform1d(glGetUniformLocation(program, "one"), 1.0);
    glUniform1d(glGetUniformLocation(program, "two"), 2.0);
    draw(program);
    for (int j = 0; j < 4; j++) EXPECT(got[5][j] == 0);
    EXPECT(same(wide(0, 0), (1.0 / 3.0 + 7) * -2.5) && same(wide(0, 1), 9.0 + sqrt(2.0)));
    glDeleteProgram(program);
}

// Each check of the shader sets a bit; the CPU expects all of them.
static void expect_bits(GLuint program, const char *what) {
    draw(program);
    for (int i = 0; i < PAIRS; i++) if (got[i][0] != got[i][1] || got[i][1] == 0) {
        fprintf(stderr, "%s: pixel %d passed 0x%x of 0x%x\n", what, i, got[i][0], got[i][1]);
        exit(1);
    }
}
#define CHECKS "uint passed = 0u, all = 0u; void check(bool ok) { all = all * 2u + 1u; passed = passed * 2u + uint(ok); }\n"

static void uniforms(void) {
    GLuint program = program_of(whole, "#version 400 core\nout uvec4 color; uniform double s; uniform dvec2 v2; uniform dvec3 v3[3]; uniform dvec4 v4; uniform dmat2x3 m23[2]; uniform dmat4 m4; uniform double d = 0.1lf; uniform dmat2 dm = dmat2(1, 2, 3, 4);\n"
        "struct S { float f; double d; dvec3 v; }; uniform S st[2];\n" CHECKS
        "void main() { check(s == 0.1lf); check(v2 == dvec2(1.5, -2.25)); for (int i = 0; i < 3; i++) check(v3[i] == dvec3(i, i + 0.5, -i)); check(v4.wzyx == dvec4(4, 3, 2, 1));\n"
        "for (int i = 0; i < 2; i++) check(m23[i] == dmat2x3(dvec3(1, 2, 3) + i * 10, dvec3(4, 5, 6) + i * 10)); check(m4[2] == dvec4(9, 10, 11, 12)); check(m4[1][3] == 8.0); check(d == 0.1lf); check(dm[1] == dvec2(3, 4)); check(st[1].d == 0.7lf && st[1].v == dvec3(0.1lf, 0.2lf, 0.3lf));\n"
        "color = uvec4(passed, all, 0, 0); }");
    glUseProgram(program);
    GLint s = glGetUniformLocation(program, "s"), v3 = glGetUniformLocation(program, "v3"), m23 = glGetUniformLocation(program, "m23"), m4 = glGetUniformLocation(program, "m4");
    glUniform1d(s, 0.1);
    glUniform2d(glGetUniformLocation(program, "v2"), 1.5, -2.25);
    const double three[] = {0, 0.5, 0, 1, 1.5, -1, 2, 2.5, -2}, four[] = {1, 2, 3, 4};
    glUniform3dv(v3, 3, three);
    glUniform4dv(glGetUniformLocation(program, "v4"), 1, four);
    const double rows[] = {1, 4, 2, 5, 3, 6, 11, 14, 12, 15, 13, 16};
    glUniformMatrix2x3dv(m23, 2, GL_TRUE, rows);
    double sixteen[16];
    for (int i = 0; i < 16; i++) sixteen[i] = i + 1;
    glUniformMatrix4dv(m4, 1, GL_FALSE, sixteen);
    glUniform1d(glGetUniformLocation(program, "st[1].d"), 0.7);
    const double tenths[] = {0.1, 0.2, 0.3};
    glUniform3dv(glGetUniformLocation(program, "st[1].v"), 1, tenths);
    NO_ERROR();
    double back[16];
    glGetUniformdv(program, s, back);
    EXPECT(back[0] == 0.1);
    glGetUniformdv(program, glGetUniformLocation(program, "v3[2]"), back);
    EXPECT(back[0] == 2 && back[1] == 2.5 && back[2] == -2);
    glGetUniformdv(program, glGetUniformLocation(program, "m23[1]"), back);
    for (int i = 0; i < 6; i++) EXPECT(back[i] == 11 + i);
    float singles[16];
    glGetUniformfv(program, m4, singles);
    for (int i = 0; i < 16; i++) EXPECT(singles[i] == i + 1);
    // Integer queries round to the nearest.
    const double parts[] = {2.75, -2.75, 1e20, 3.25};
    glUniform4dv(glGetUniformLocation(program, "v4"), 1, parts);
    GLint nearest[4];
    glGetUniformiv(program, glGetUniformLocation(program, "v4"), nearest);
    EXPECT(nearest[0] == 3 && nearest[1] == -3 && nearest[2] == INT32_MAX && nearest[3] == 3);
    glUniform4dv(glGetUniformLocation(program, "v4"), 1, four);
    glGetUniformdv(program, glGetUniformLocation(program, "d"), back);
    EXPECT(back[0] == 0.1);
    NO_ERROR();
    glUniform1f(s, 1.0f);
    ERROR_IS(GL_INVALID_OPERATION);
    glUniform2d(s, 1, 2);
    ERROR_IS(GL_INVALID_OPERATION);
    glUniform3dv(v3, -1, three);
    ERROR_IS(GL_INVALID_VALUE);
    GLenum type;
    GLint size;
    char name[32];
    int found = 0;
    for (GLuint k = 0; k < 16; k++) {
        glGetActiveUniform(program, k, sizeof name, NULL, &size, &type, name);
        if (glGetError() != GL_NO_ERROR) break;
        if (!strcmp(name, "s")) { EXPECT(type == 0x140A && size == 1); found++; }
        if (!strcmp(name, "v3[0]")) { EXPECT(type == 0x8FFD && size == 3); found++; }
        if (!strcmp(name, "m23[0]")) { EXPECT(type == 0x8F49 && size == 2); found++; }
        if (!strcmp(name, "m4")) { EXPECT(type == 0x8F48); found++; }
    }
    EXPECT(found == 4);
    expect_bits(program, "uniforms");
    glDeleteProgram(program);

    // A std140 block, its matrices in both orders: double 8, dvec2 16, dvec3 and dvec4 32 bytes aligned.
    program = program_of(whole, "#version 400 core\nout uvec4 color; struct S { double d; dvec3 v; };\n"
        "layout(std140) uniform B { float f; double d; dvec2 v2; dvec3 v3; float g; double a[2]; dmat2 m2; layout(row_major) dmat2x3 r23; dmat2x3 c23; layout(row_major) dmat4 r4[2]; S s; dvec4 v4; } b;\n" CHECKS
        "dmat2x3 whole(dmat2x3 m) { return m; }\n"
        "void main() { check(b.d == 1.5); check(b.v2 == dvec2(2, 3)); check(b.v3 == dvec3(4, 5, 6)); check(b.g == 7.0); check(b.a[1] == 9.0); check(b.a[0] == 8.0); check(b.m2 == dmat2(10, 11, 12, 13));\n"
        "int i = int(b.f); check(b.r23[1] == dvec3(21, 22, 23)); check(b.r23[i][2] == 23.0); check(whole(b.r23) == dmat2x3(18, 19, 20, 21, 22, 23)); check(whole(b.c23) == dmat2x3(24, 25, 26, 27, 28, 29)); check(b.c23[i][i] == 28.0);\n"
        "check(b.r4[1][2].yz == dvec2(56, 57)); check(b.r4[i][3][i] == 60.0); check(b.s.v == dvec3(71, 72, 73)); check(b.s.d == 70.0); S copy = b.s; check(copy == b.s); check(b.v4[i] == 81.0); color = uvec4(passed, all, 0, 0); }");
    GLuint block = glGetUniformBlockIndex(program, "B");
    GLint bytes = 0;
    glGetActiveUniformBlockiv(program, block, GL_UNIFORM_BLOCK_DATA_SIZE, &bytes);
    const char *members[] = {"B.d", "B.v2", "B.v3", "B.g", "B.a[0]", "B.m2", "B.r23", "B.c23", "B.r4[0]", "B.s.d", "B.s.v", "B.v4"};
    const GLint offsets_wanted[] = {8, 16, 32, 56, 64, 96, 128, 192, 256, 512, 544, 576};
    GLuint indices[12];
    GLint offsets[12];
    glGetUniformIndices(program, 12, members, indices);
    glGetActiveUniformsiv(program, 12, indices, GL_UNIFORM_OFFSET, offsets);
    NO_ERROR();
    for (int k = 0; k < 12; k++) if (offsets[k] != offsets_wanted[k]) { fprintf(stderr, "%s lies at %d, expected %d\n", members[k], offsets[k], offsets_wanted[k]); exit(1); }
    EXPECT(bytes >= 608 && bytes <= 1024);
    double data[128] = {0};
    ((float *)data)[0] = 1.0f;
    data[1] = 1.5; data[2] = 2; data[3] = 3; data[4] = 4; data[5] = 5; data[6] = 6; ((float *)data)[14] = 7.0f;
    data[8] = 8; data[10] = 9;
    for (int k = 0; k < 4; k++) data[12 + k] = 10 + k;
    for (int row = 0; row < 3; row++) for (int c = 0; c < 2; c++) data[16 + 2 * row + c] = 18 + 3 * c + row;
    for (int c = 0; c < 2; c++) for (int row = 0; row < 3; row++) data[24 + 4 * c + row] = 24 + 3 * c + row;
    for (int m = 0; m < 2; m++) for (int row = 0; row < 4; row++) for (int c = 0; c < 4; c++) data[32 + 16 * m + 4 * row + c] = 31 + 16 * m + 4 * c + row;
    data[64] = 70; data[68] = 71; data[69] = 72; data[70] = 73; data[72] = 80; data[73] = 81;
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffer);
    glBufferData(GL_UNIFORM_BUFFER, sizeof data, data, GL_STATIC_DRAW);
    expect_bits(program, "a std140 block");
    glDeleteProgram(program);
}

static void language(void) {
    GLuint program = program_of(whole, "#version 400 core\nout uvec4 color; uniform double one, two; uniform int three;\n" CHECKS
        "struct S { double d; dvec2 v[2]; dmat2x3 m; float f; }; double twice(double x) { return x * 2; } void both(double x, out double y, inout dvec3 z) { y = x + 1; z.yx = z.xy; } int which(float x) { return 1; } int which(double x) { return 2; }\n"
        "dmat3 made(dvec3 a) { return dmat3(a, a * two, a * -1); }\n"
        "void main() { dvec3 a = dvec3(one, two, 3); int i = three - 1; dvec4 v = dvec4(a, 4); check(v[i] == 3.0); v[i] = 7; v.xw = v.wx; v[0] += one; check(v == dvec4(5, 2, 7, 1)); v++; --v; v *= 2; check(v.x == 10.0 && -v.y == -4.0);\n"
        "dmat3 m = made(a); check(m[1] == dvec3(2, 4, 6)); m[2][i] = 9; m[i - 1].x = 8; check(m[2].z == 9.0 && m[1][0] == 8.0); m = made(a); check(transpose(m)[2] == dvec3(3, 6, -3)); check(m * dvec3(1, 1, 2) == a); check(dvec3(1, 1, 2) * m == dvec3(9, 18, -9));\n"
        "dmat2x3 t = dmat2x3(1, 2, 3, 4, 5, 6); dmat3x2 u = transpose(t); check(u * t == dmat2(14, 32, 32, 77)); check(matrixCompMult(t, t)[1] == dvec3(16, 25, 36)); check(outerProduct(dvec2(1, 2), dvec3(3, 4, 5))[2] == dvec2(5, 10)); check(determinant(dmat3(2, 0, 0, 0, 3, 0, 0, 1, 4)) == 24.0); check(inverse(dmat2(2, 0, 0, 4)) == dmat2(0.5, 0, 0, 0.25));\n"
        "S s; s.d = one; s.v[0] = dvec2(1, 2); s.v[1] = s.v[0] * 3; s.m = t; s.f = 1.0; S r = s; check(r == s); r.m[1].z += 1; check(r != s && r.v[i - 1].y == 6.0); double y; both(two, y, a); check(y == 3.0 && a == dvec3(2, 1, 3)); double w = one > two ? one : twice(two); check(w == 4.0);\n"
        "check(which(one) == 2); check(which(1.0) == 1); check(which(three) == 1); float f = float(two); double g = f + three; check(g == 5.0); check(three < one + 3 && 3u > two); check(vec2(dvec2(0.1lf, 2)) == vec2(0.1, 2)); check(ivec2(dvec2(-2.9lf, 7.9lf)) == ivec2(-2, 7)); check(bvec2(dvec2(0, 0.5)) == bvec2(false, true)); check(dvec2(bvec2(true, false)) == dvec2(1, 0));\n"
        "check(dot(a, a) == 14.0 && length(dvec2(3, 4)) == 5.0); check(cross(dvec3(1, 0, 0), dvec3(0, 1, 0)) == dvec3(0, 0, 1)); check(mix(one, two, 0.5lf) == 1.5); check(clamp(a, 1.5, 2.5) == dvec3(2, 1.5, 2.5)); check(mod(7.5lf, two) == 1.5); check(step(1.0lf, dvec2(0.5, 1)) == dvec2(0, 1)); check(fma(two, two, one) == 5.0); check(lessThan(dvec2(1, 2), dvec2(2, 1)) == bvec2(true, false)); check(sign(dvec3(-3, 0, 2)) == dvec3(-1, 0, 1)); check(fract(2.25lf) == 0.25);\n"
        "int e; double part = frexp(12.0lf, e); check(part == 0.75 && e == 4); check(ldexp(0.75lf, 4) == 12.0); double whole; check(modf(-2.5lf, whole) == -0.5 && whole == -2.0); double list[3] = double[3](one, two, 3); double sum = 0; for (int k = 0; k < list.length(); k++) sum += list[k]; check(sum == 6.0); color = uvec4(passed, all, 0, 0); }");
    glUseProgram(program);
    glUniform1d(glGetUniformLocation(program, "one"), 1.0);
    glUniform1d(glGetUniformLocation(program, "two"), 2.0);
    glUniform1i(glGetUniformLocation(program, "three"), 3);
    // (More than 32 checks: `all` keeps the last 32 bits, all set.)
    expect_bits(program, "the language");
    glDeleteProgram(program);
}

static void stages(void) {
    // Every double type flat between the stages, alone, in arrays, structures and a block.
    GLuint program = program_of("#version 400 core\nuniform double third; struct S { double d; dvec3 v; float f; };\n"
        "flat out double s; flat out dvec3 v3; flat out S st; out Block { flat dvec2 p; vec2 q; flat double r[2]; } o; out float plain;\n"
        "void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); gl_Position = vec4(p * 4.0 - 1.0, 0, 1); s = third; v3 = dvec3(1, 2, third); st.d = third * 2; st.v = v3 * 2; st.f = 5.0; o.p = dvec2(third, 7); o.q = vec2(3); o.r[0] = 8; o.r[1] = -third; plain = 0.5; }",
        "#version 400 core\nuniform double third; struct S { double d; dvec3 v; float f; }; out uvec4 color;\n"
        "flat in double s; flat in dvec3 v3; flat in S st; in Block { flat dvec2 p; vec2 q; flat double r[2]; } o; in float plain;\n" CHECKS
        "void main() { check(s == third); check(v3 == dvec3(1, 2, third)); check(st.d == third * 2); check(st.v == dvec3(2, 4, third * 2)); check(st.f == 5.0); check(o.p == dvec2(third, 7)); check(o.q == vec2(3)); check(o.r[0] == 8.0 && o.r[1] == -third); check(plain == 0.5); color = uvec4(passed, all, 0, 0); }");
    glUseProgram(program);
    glUniform1d(glGetUniformLocation(program, "third"), 1.0 / 3.0);
    expect_bits(program, "doubles between stages");
    glDeleteProgram(program);
    program = program_of("#version 400 core\nuniform double third; flat out dmat2x3 m; flat out dmat3x2 n[2]; flat out dvec4 v4[2]; void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); gl_Position = vec4(p * 4.0 - 1.0, 0, 1); m = dmat2x3(1, 2, 3, 4, 5, third); n[0] = transpose(m); n[1] = n[0] * 2; v4[0] = dvec4(third); v4[1] = dvec4(1, 2, 3, third); }",
        "#version 400 core\nuniform double third; flat in dmat2x3 m; flat in dmat3x2 n[2]; flat in dvec4 v4[2]; out uvec4 color;\n" CHECKS
        "void main() { check(m == dmat2x3(1, 2, 3, 4, 5, third)); check(n[0] == dmat3x2(1, 4, 2, 5, 3, third)); check(n[1][2] == dvec2(6, third * 2)); check(v4[0] == dvec4(third)); check(v4[1] == dvec4(1, 2, 3, third)); color = uvec4(passed, all, 0, 0); }");
    glUseProgram(program);
    glUniform1d(glGetUniformLocation(program, "third"), 1.0 / 3.0);
    expect_bits(program, "matrices of doubles between stages");
    glDeleteProgram(program);
}

// Doubles captured by transform feedback: 8 bytes a component.
static void captured(void) {
    const char *text = "#version 400 core\nuniform double third; out dvec3 v; out float f; out dmat2 m; void main() { v = dvec3(gl_VertexID, third, 2); f = 3.0; m = dmat2(1, 2, gl_VertexID, third); gl_Position = vec4(0); }";
    const char *texts[2] = {text, "#version 400 core\nvoid main() {}"};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    const char *names[] = {"v", "m", "f"};
    glTransformFeedbackVaryings(program, 3, names, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    char log[1024] = "";
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!linked) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    glUseProgram(program);
    glUniform1d(glGetUniformLocation(program, "third"), 1.0 / 3.0);
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_STREAM_READ);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 4);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    NO_ERROR();
    const uint8_t *at = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 240, GL_MAP_READ_BIT);
    EXPECT(at);
    for (int i = 0; i < 4; i++, at += 60) {
        double d[7];
        float f;
        memcpy(d, at, 56);
        memcpy(&f, at + 56, 4);
        EXPECT(d[0] == i && d[1] == 1.0 / 3.0 && d[2] == 2 && d[3] == 1 && d[4] == 2 && d[5] == i && d[6] == 1.0 / 3.0 && f == 3.0f);
    }
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glDeleteProgram(program);
}

// Vectors of doubles captured from several vertices a geometry stage emits.
static void captured_emits(void) {
    const char *texts[3] = {
        "#version 400 core\nflat out dvec3 v; void main() { v = dvec3(gl_VertexID, 1.0lf / 3.0lf, 5); gl_Position = vec4(0); }",
        "#version 400 core\nlayout(points) in; layout(points, max_vertices = 3) out; flat in dvec3 v[]; flat out dvec3 w; flat out dvec2 u[2];\nvoid main() { for (int i = 0; i < 2; i++) { w = v[0] * double(i + 1); u[0] = v[0].zx; u[1] = dvec2(i); EmitVertex(); } w = v[0]; u[0] = dvec2(8); u[1] = dvec2(9); EmitVertex(); }",
        "#version 400 core\nvoid main() {}"};
    const GLenum kinds[3] = {GL_VERTEX_SHADER, 0x8DD9 /* GL_GEOMETRY_SHADER */, GL_FRAGMENT_SHADER};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 3; k++) {
        GLuint shader = glCreateShader(kinds[k]);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    const char *names[] = {"w", "u"};
    glTransformFeedbackVaryings(program, 2, names, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    glUseProgram(program);
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_STREAM_READ);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 2);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    NO_ERROR();
    const uint8_t *at = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 6 * 56, GL_MAP_READ_BIT);
    EXPECT(at);
    for (int i = 0; i < 6; i++, at += 56) {
        double d[7], times = i % 3 == 1 ? 2 : 1, point = i / 3;
        memcpy(d, at, 56);
        EXPECT(d[0] == point * times && d[1] == 1.0 / 3.0 * times && d[2] == 5 * times);
        if (i % 3 == 2) EXPECT(d[3] == 8 && d[4] == 8 && d[5] == 9 && d[6] == 9);
        else EXPECT(d[3] == 5 && d[4] == point && d[5] == i % 3 && d[6] == i % 3);
    }
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glDeleteProgram(program);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
#define LOAD(name) name = (name##_proc)eglGetProcAddress(#name); EXPECT(name)
    LOAD(glUniform1d); LOAD(glUniform2d); LOAD(glUniform3dv); LOAD(glUniform4dv); LOAD(glUniformMatrix2x3dv); LOAD(glUniformMatrix4dv); LOAD(glGetUniformdv);
    GLuint array, target, framebuffer;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenTextures(1, &target);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, target);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, W, W, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, NULL);
    glActiveTexture(GL_TEXTURE0);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, W, W);
    const char *only = getenv("DOUBLES_ONLY");
    if (!only || *only == 'a') arithmetic();
    if (!only || *only == 'u') uniforms();
    if (!only || *only == 'l') language();
    if (!only || *only == 's') stages();
    const char *backend = getenv("TEZHIP_GL_TARGET");
    if (!(backend && !strcmp(backend, "vulkan")) && (!only || *only == 'c')) { captured(); captured_emits(); }    // (host Vulkan captures nothing)
    eglTerminate(display);
    puts("gl_doubles: ok");
    return 0;
}
