#!/usr/bin/env python3
"""Fetch the pinned third-party sources the external suites (Direct3D, GLSL) build from.

Test tooling only: nothing fetched here is linked into, or shipped with, Tezhip. Archives
and single files are downloaded into build/third_party/download, checked against their
SHA-256, and unpacked or copied under build/third_party/<name>. Nothing is fetched while
configuring or building.

  vkd3d          vkd3d 2.1 (LGPL-2.1-or-later): vkd3d-compiler compiles the HLSL
                 fixtures to DXBC, and its shader_runner with its tests/hlsl files is
                 suite X1. tests/suites/build_vkd3d.py builds it.
  spirv-headers  SPIRV-Headers, which vkd3d's build includes.
  wine           Wine 11.22's dlls/d3d11/tests/d3d11.c (suite X2) and dlls/dxgi/tests/
                 dxgi.c (suite X3), dlls/d3d9/tests (suite X8) and dlls/d3d8/tests (suite
                 X9), dlls/d3d10core/tests (X12), dlls/d3d10_1/tests and dlls/d3d10/tests/
                 device.c and d3dcompiler_43/tests/reflection.c (X13, as Wine builds them into d3d10's tests) and
                 dlls/d3d10/tests/effect.c (X14), its test framework, the IDL files and winerror.h whose data
                 declarations (constants, IIDs, plain structures) the compatibility layer
                 generates, and include/d3d9*.h and d3d8*.h, which check_header.py compares
                 Tezhip's D3D9 and D3D8 headers with (LGPL-2.1-or-later).
  sdk-headers    Microsoft's recompiled SDK headers from microsoft/win32metadata (MIT),
                 which tests/suites/check_header.py compares include/tezhip/d3d11.h and
                 (--d3d10) include/tezhip/d3d10.h with.
  glslang        glslang 16.6.0, Khronos's reference GLSL compiler (BSD-3-Clause and
                 others, its LICENSE.txt): glslangValidator is suite X11's oracle, over the
                 GLSL ES 1.00 shaders of its Test directory. tests/suites/build_glslang.py
                 builds it.
  vk-gl-cts      VK-GL-CTS opengl-es-cts-3.2.14.1 (Apache-2.0), Khronos's conformance tests:
                 dEQP-EGL and dEQP-GLES2 are suite X10, run against Tezhip's libEGL.
                 tests/suites/build_deqp.py builds them with the next four.
  cts-spirv-tools, cts-glslang, cts-spirv-headers, cts-libpng, cts-amber, cts-jsoncpp
                 The commits and release VK-GL-CTS's external/fetch_sources.py pins for
                 that tag (SPIRV-Tools, glslang and amber Apache-2.0 and others,
                 SPIRV-Headers MIT-style, libpng its own licence, jsoncpp MIT or public
                 domain): dEQP's framework links the first four; its configuration needs
                 amber and jsoncpp, which only its Vulkan tests build.

A tree whose pins match is left as it is. A changed pin unpacks the source again.
"""
import argparse
import hashlib
import json
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

root = Path(__file__).resolve().parents[2]
third_party = root / "build/third_party"
downloads = third_party / "download"
stamp_name = ".tezhip-fetch.json"

WINE = "9f8c4ae4d35c7ff4153267aba9618c026f5f5583"   # wine-11.22
WIN32METADATA = "15fc870a5e96df7c560877ff30136c0fb5a21e9b"
GLSLANG = "e1b562a8bed273a02f30b59b66a5d499793cede5"   # glslang 16.6.0 (2026-09-11)
VK_GL_CTS = "067e8832315e79817ede1c4863804e440f5d1c80"   # opengl-es-cts-3.2.14.1 (2026-06-16)
# What that tag's external/fetch_sources.py pins.
CTS_SPIRV_TOOLS = "65b2ace21293057714b7fa1e87bd764d3dcef305"
CTS_GLSLANG = "7881226269b1596feb604515743f528f02041375"
CTS_SPIRV_HEADERS = "babee77020ff82b571d723ce2c0262e2ec0ee3f1"
CTS_AMBER = "83c140b6f67f45220956b1971e83a53588b4c426"
CTS_JSONCPP = "9059f5cad030ba11d37818847443a53918c327b1"

# name: ("archive", file name, URL, SHA-256) or ("files", URL base, {path: SHA-256})
SOURCES = {
    "vkd3d": ("archive", "vkd3d-2.1.tar.xz", "https://dl.winehq.org/vkd3d/source/vkd3d-2.1.tar.xz",
              "7510146aff2adfb4ae07ab890701a607e5ff7c66e57100cfc9f630ec92eeda6a"),
    "spirv-headers": ("archive", "spirv-headers-01e0577.tar.gz",
                      "https://codeload.github.com/KhronosGroup/SPIRV-Headers/tar.gz/01e0577914a75a2569c846778c2f93aa8e6feddd",
                      "494bd30dc13ba798af70edd989f8df82c90757c8ce9433598480f5e00e04c454"),
    "wine": ("files", f"https://gitlab.winehq.org/wine/wine/-/raw/{WINE}/", {
        "LICENSE": "ae025f125a5d639f0f7abe5146efa1e3d7453cc10b744b2910806fa3f46626ef",
        "COPYING.LIB": "e237fa56668030e928551ddd60f05df5fe957f75eab874bbd017e085ed722e7c",
        "dlls/d3d11/tests/d3d11.c": "0f420426b9e73572f92d7e0200fd31e67e2535ac920c3a6f5e2f2adcae71dc55",
        "dlls/dxgi/tests/dxgi.c": "c15243d00b7fb125661971816f8794a73fe4f44e9899bfd2822d9e09d98ceb85",
        "dlls/d3d9/tests/d3d9ex.c": "33d9a4ddab88d29490bf0c8bf1c3e1c0a776e50346eac2c626bbbe1e2e2dce18",
        "dlls/d3d9/tests/device.c": "5bef4aa7bb287fa6045d8dbc3c1be2cb4c1180f8beed1c2ce12ca2da36fdd020",
        "dlls/d3d9/tests/stateblock.c": "aabd39dc88904bf5dd308c80f8bb93cf091ff157e4345b7231a6594962382661",
        "dlls/d3d9/tests/visual.c": "5a5a8dd978b588487b19479c60cfffbd21a6119aba2d9ede5a4c32797c863fb6",
        "dlls/d3d9/tests/utils.h": "eb35c760222fb2ee29f4e04db3477db62e6eb6d86fdcd6eb6bf3745e7908fa78",
        "dlls/d3d8/tests/device.c": "ab5105aaf3fa43e09576a07fcd288c9c6cdec4281aca152bad360c6d77410c36",
        "dlls/d3d8/tests/stateblock.c": "189fa424dce05e6f55fcaf720cf2bcc44be4e2fc84d30a3d677e74e1210422bb",
        "dlls/d3d8/tests/visual.c": "e63969713cccb44fb16bcdd62b9135feefa39c5a51f5bf8e1567b48a9a60709d",
        "dlls/d3d10core/tests/d3d10core.c": "c33848b8e8be156b325031d31e40925d3863f5ecf8544ae1f279ffb48d9cebd9",
        "dlls/d3d10_1/tests/d3d10_1.c": "0369c518af1e96f8a9ae6c0ccc9498606acbd413c9667577b8022d2ca432457c",
        "dlls/d3d10/tests/device.c": "ade80dda5b59cea1818deac05cb632c6e86a2521a43fa0165f990d19806842b0",
        "dlls/d3d10/tests/effect.c": "50a1ae7bef084a4e8edfd3f2f04b3157a7b68a2f2cf5396250dada5d997d4e7b",
        "dlls/d3dcompiler_43/tests/reflection.c": "d5b442c980b5a03d017caa0b9c51a919119ed26745ac551cfa09dcfa6cd9bc94",
        "include/d3d9.h": "fb49b3c44acec5e100a5c0ff1622f7d0207842d87fc513b49047a818e8c351b2",
        "include/d3d9types.h": "c42e476abfb1733d008dbd9b244f0b8f291d93af5c2ef05ed6763ad70cbe6c03",
        "include/d3d9caps.h": "c2d0e534dccaa47eb211dc491a668ab1823dea087cc5bbdc05e1d11ad46efa8f",
        "include/d3d8.h": "e03c863023535cdb80a7adf97f274da6d74c23ec78e20a3cc2447451c572f89b",
        "include/d3d8types.h": "548f06814678d5b4f4fd8a81720c43f1aa4f495d6c3e3f8baa4b4be4cf183169",
        "include/d3d8caps.h": "242b785317aece7fe477e82fa4dcd293a7f482452e04256cd0082b08703351a2",
        "include/wine/test.h": "2a8b0cb6dcf26a4affc21ffa6423e2ae79f5c2b2fa15a0e016d5b73d663bb81d",
        "include/d3d10misc.h": "b10c48c34b1b1f3ea1693c4fed5dd923490b451bc1492171c6537ef935a69384",
        "include/d3dcommon.idl": "8ff28f6c141bcbc87acf31636bccc1b04ca679ef5d5308ffa139db24a30c54c4",
        "include/d3d10.idl": "db36a91474062488622e8b815966866a58b0c27e3d5da69726f4e73fd3c1b9e1",
        "include/d3d10_1.idl": "0b70ca875308e1a12cc738fc879c77d1aee255ddf83feaf6461483d6f57a92a1",
        "include/d3d11.idl": "140870c7a6067d3378619a49b8d54775b0d7b8f55d16455becc532c9715c2354",
        "include/d3d11_1.idl": "4be06c76f57e365a2b175074f50bcc11489e649c6273f41ee49a44631fbe28d1",
        "include/d3d11_2.idl": "a8b7237bbaa0d76e44cc759c0654b4908181b52de23d3682a5a7e64b89a17de0",
        "include/d3d11_3.idl": "8b8cd44b5d7d89231340b78e23309e2375558c25a55cf2db03c7de5d4fe63882",
        "include/d3d11_4.idl": "b6977cb9051edfb5e7ca7a05cbf0473b7aaedd2552581aae19996f6307a5359a",
        "include/d3d11sdklayers.idl": "33cae9bf0810fd88f0c0f37cf98dd2f6c40332e815cf8fc0cd5fff36a9b8a967",
        "include/dxgicommon.idl": "7b2ba9c0fc1421a5b8d38b3cfe9f1b6d9766599671c2f45c1dd244f431b625e7",
        "include/dxgiformat.idl": "646e01778dc5be9137abe0bea291d57fbbc2a690e07f8884e1945a779914b328",
        "include/dxgitype.idl": "bc41d1844a8375724c039e8a8dc8fde1336045363b4aff7999d6d2f2c8b4a248",
        "include/dxgi.idl": "13e0ad23a4381094144c36241bfd9257040586b5f6256e2d34c111a6c0d993c4",
        "include/dxgi1_2.idl": "1a42371382e58c18ac63428a2cfc9079f51619883bbdd6a538b048c17814b3d0",
        "include/dxgi1_3.idl": "b07fc707f421333d409795fe18586af11c9eaa61605909c60222a09cf37aa68a",
        "include/dxgi1_4.idl": "052409feea583f1aefc3afa19b62dd616090a3b960a03852ec730dd4f3167b02",
        "include/dxgi1_5.idl": "8e96bc3c7c57cca352ccec4c4d40bbe4231cabd253a7f9f48bde5e317e6a1c74",
        "include/dxgi1_6.idl": "2de5923b42b8773eebac0d4d4b0728bdb42d72efee6e84f3f589249e0c869575",
        "include/winerror.h": "3a35e1ec9f289748e130b2cd99e1ee5d0c3599618bf06631438d6c92db4992b6",
    }),
    "glslang": ("archive", "glslang-16.6.0.tar.gz", f"https://codeload.github.com/KhronosGroup/glslang/tar.gz/{GLSLANG}",
                "907174a24713c6202c146f164bf81783f1fbc79c8cb821a30f18f159eb980312"),
    "vk-gl-cts": ("archive", "vk-gl-cts-opengl-es-cts-3.2.14.1.tar.gz",
                  f"https://codeload.github.com/KhronosGroup/VK-GL-CTS/tar.gz/{VK_GL_CTS}",
                  "ce9f37f536373b6d616cdf854876477be79503999b655d90bb2e0e9483d502df"),
    "cts-spirv-tools": ("archive", f"spirv-tools-{CTS_SPIRV_TOOLS[:7]}.tar.gz",
                        f"https://codeload.github.com/KhronosGroup/SPIRV-Tools/tar.gz/{CTS_SPIRV_TOOLS}",
                        "2eae8a05988059199c7ba5f17384cf0f7dfd0a1fcca3dce2761cb821f987522a"),
    "cts-glslang": ("archive", f"glslang-{CTS_GLSLANG[:7]}.tar.gz",
                    f"https://codeload.github.com/KhronosGroup/glslang/tar.gz/{CTS_GLSLANG}",
                    "98a324aba1c917a32a0ff72181bdcf035531d2a4687939993ea940939f1b40f9"),
    "cts-spirv-headers": ("archive", f"spirv-headers-{CTS_SPIRV_HEADERS[:7]}.tar.gz",
                          f"https://codeload.github.com/KhronosGroup/SPIRV-Headers/tar.gz/{CTS_SPIRV_HEADERS}",
                          "7a997a11fbe2af478c28617e838eb1928885a5d1b073bdae6cf2ce401a8755b3"),
    "cts-libpng": ("archive", "libpng-1.6.50.tar.gz", "https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.50.tar.gz",
                   "71158e53cfdf2877bc99bcab33641d78df3f48e6e0daad030afe9cb8c031aa46"),
    "cts-amber": ("archive", f"amber-{CTS_AMBER[:7]}.tar.gz", f"https://codeload.github.com/google/amber/tar.gz/{CTS_AMBER}",
                  "4f4d28a3dc60722e36a35385f52cebad16e482a7000da03ea4175d37ac5a64cf"),
    "cts-jsoncpp": ("archive", f"jsoncpp-{CTS_JSONCPP[:7]}.tar.gz",
                    f"https://codeload.github.com/open-source-parsers/jsoncpp/tar.gz/{CTS_JSONCPP}",
                    "e7a12f50c2125abc9e4b2a38f399393503b6eebd5b4ab75ebb7df1664e768ce7"),
    "sdk-headers": ("files", f"https://raw.githubusercontent.com/microsoft/win32metadata/{WIN32METADATA}/", {
        "LICENSE": "f77e90e19aa86612b0d6f3c8b25e0289590e73c841e2e6c80dad0072d3b2a69b",
        "generation/WinSDK/RecompiledIdlHeaders/um/Unknwnbase.h": "2f8d3938ec7c830a3f8167b9ce215d09a9bf3b3c5de955ce7c377d9be9e4c2bc",
        "generation/WinSDK/RecompiledIdlHeaders/um/D3DCommon.idl": "94f7af982291035da4c2384ee13c3ab3a6819c8fdc04d3bc57d673b8b44f747f",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d11.h": "7e14246a9bf376a01bf9657034b6afb44f700058c7209adde23359ad8f8c08b0",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d11_1.h": "1a8c12db6a4f48d89e2e834632c06f0455ddfe05b207a531e1b5f82be4f4da14",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d11_4.h": "0096925fd6c4570dbebcf1b5969bf4b94ae6903d545e598bafd9b09a58d00697",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d11sdklayers.h": "050767f1693a445368de872d0c2090bd4d7b96160cb852aec3444ae8446a9c6e",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d11on12.h": "4e1660e8593a5b054a63e89704c92dcc4a4a5a10a4cd8302704968a923e9df42",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10.h": "bf38762728d03255db71206af50b85f6c11676520ec1672f139c59adeeb26b13",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10_1.h": "883b294f73ecb83f7ea07c740e1b4965ecde61974ed2762807b72858528adfc2",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10misc.h": "c077f910a3d1f8ff6f90f2ed99679182c9f11ee17e733233794c2e0d71345674",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10shader.h": "2f7913e1c170e7c97b1babb970e6a636acd55e0f4cc49b490b4871e04be5d225",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10_1shader.h": "a256c5eb824e660349d5a9d181b3358928cf05195642b196967d727a7e93eb12",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10effect.h": "f304248263e520240ab327a3ad2cbfcdf1e16647f3da5c3220511932c6a403be",
        "generation/WinSDK/RecompiledIdlHeaders/um/d3d10sdklayers.h": "03a0335bd045f7eabe8cdf88887d4110dba26d15c0f06b7d1fcae3e57cdfd0c5",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgi.h": "ee21f6792f9d3f65c5007272be92bdf916aaa91491031142909124a37a4f8dd5",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgiformat.h": "48df2f31927ce6167597c6fb41046ca4d9d771de9e11dac80f44a900d66162dd",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgitype.h": "7f57448023be63e75734f44d4ed5188d42ffa916d5350d496884c2287e0e62d1",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgicommon.h": "faacc35ac0389a8bb8cb980fa3ad6bd811b703b286f0632be2ada63e778ea8f0",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgi1_2.h": "0dc28053ea085d6a53df74ea33b5479bec23c959e349362148cbb85bd065677b",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgi1_3.h": "ff5a559a6ccbb93361eacd50c6ffc4398a9bd0bc4511b9961ec27549cb5229c5",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgi1_4.h": "bc291541f40690eacb0433704d6f6ecf123aa2f104c3d6a6984d96ba2693bdf3",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgi1_5.h": "18a3bdc57c234bf6ebf7e8f16663ec6755701e99cf9d40b06d324a447650faaf",
        "generation/WinSDK/RecompiledIdlHeaders/shared/dxgi1_6.h": "4c80fbc8e04c5df7daeee45ae6292a0e9a3dbbc2d7aa4849b4314a46a5578f48",
    }),
}

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("names", nargs="*", metavar="name", help=f"sources to fetch: {', '.join(SOURCES)} (default: all)")
parser.add_argument("--seed", type=Path, action="append", default=[],
                    help="a directory searched (recursively, by SHA-256) for a pinned file before downloading it")
args = parser.parse_args()
if unknown := [name for name in args.names if name not in SOURCES]:
    parser.error(f"unknown source {', '.join(unknown)}; choose from {', '.join(SOURCES)}")


def digest(path):
    hash = hashlib.sha256()
    with open(path, "rb") as file:
        while block := file.read(1 << 20):
            hash.update(block)
    return hash.hexdigest()


seeds = None


def seeded(expected):
    """A file with the expected hash under a --seed directory, or None."""
    global seeds
    if seeds is None:
        seeds = {}
        for directory in args.seed:
            for path in directory.rglob("*"):
                if path.is_file() and path.stat().st_size < (64 << 20):
                    seeds.setdefault(digest(path), path)
    return seeds.get(expected)


def download(path, address, expected):
    """`path` under build/third_party/download, downloaded (or copied from a seed) unless
    a copy with the expected hash is there already."""
    if path.is_file() and digest(path) == expected:
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_name(path.name + ".partial")
    if seed := seeded(expected):
        print(f"  copying {seed}")
        shutil.copyfile(seed, partial)
    else:
        print(f"  downloading {address}")
        with urllib.request.urlopen(address, timeout=60) as response, open(partial, "wb") as file:
            shutil.copyfileobj(response, file, 1 << 20)
    actual = digest(partial)
    if actual != expected:
        partial.unlink()
        sys.exit(f"fetch: {address} has SHA-256 {actual}, expected {expected}")
    partial.replace(path)
    return path


def without_top(member, path):
    """Drops the archive's top directory, then applies the data filter, which refuses
    absolute paths, links out of the tree and special files."""
    _, _, name = member.name.partition("/")
    if not name:
        return None
    changes = {"name": name}
    if member.islnk():
        changes["linkname"] = member.linkname.partition("/")[2]
    return tarfile.data_filter(member.replace(**changes, deep=False), path)


def fetch(name):
    tree = third_party / name
    source = SOURCES[name]
    stamp = tree / stamp_name
    if stamp.is_file() and json.loads(stamp.read_text()) == list(source):
        print(f"{name}: up to date in {tree.relative_to(root)}")
        return
    print(f"{name}:")
    staging = tree.with_name(name + ".partial")
    shutil.rmtree(staging, ignore_errors=True)
    staging.mkdir(parents=True)
    if source[0] == "archive":
        _, archive, address, sha256 = source
        with tarfile.open(download(downloads / archive, address, sha256)) as unpacked:
            unpacked.extractall(staging, filter=without_top)
    else:
        _, base, files = source
        for relative, sha256 in files.items():
            path = download(downloads / f"{name}-{base.rstrip('/').rsplit('/', 1)[-1][:12]}" / relative, base + relative, sha256)
            (staging / relative).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, staging / relative)
    (staging / stamp_name).write_text(json.dumps(list(source), indent=1) + "\n")
    shutil.rmtree(tree, ignore_errors=True)
    staging.rename(tree)
    print(f"  unpacked into {tree.relative_to(root)}")


for name in args.names or SOURCES:
    fetch(name)
