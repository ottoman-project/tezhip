#!/usr/bin/env python3
"""Fetch the third-party apps and test suites that test Tezhip's Vulkan driver.

Every source is a GitHub archive at a pinned tag or commit. Archives are
downloaded into build/third_party/download, checked against their SHA-256 and
unpacked under build/third_party/<name>, with submodules and external sources at
their paths. Nothing is fetched while configuring or building: the build rules and
app tests use only what this script unpacked.

  vulkan-tools  Vulkan-Tools at the SDK tag of the 1.4.341 loader, for vkcube.
  samples       Sascha Willems' Vulkan samples, with glm and the asset pack.
  cts           The Vulkan CTS (VK-GL-CTS), with the external sources deqp-vk needs
                on macOS at the revisions its external/fetch_sources.py pins.
  api-dump      LunarG's VulkanTools at the 1.4.341 SDK tag, for the API dump layer
                the run-time census uses, with valijson at the version its
                scripts/known_good.json pins.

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


def github(archive, repository, revision, sha256, at=".", copies=()):
    """An archive of a GitHub repository at a revision (a commit or refs/tags/<tag>),
    unpacked at `at` in the tree. `copies` are (from, to) files, relative to `at`,
    copied after unpacking."""
    return archive, f"https://codeload.github.com/{repository}/tar.gz/{revision}", sha256, at, tuple(copies)


# name: [(archive, URL, SHA-256 of the archive, path in the tree, copies)]
SOURCES = {
    "vulkan-tools": [
        github("vulkan-tools-1.4.341.0.tar.gz", "KhronosGroup/Vulkan-Tools", "refs/tags/vulkan-sdk-1.4.341.0",
               "dc65f1ea97dd0b2155c2281a79e87d27183c0737fb96377744091a3c8460ae1e"),
    ],
    "samples": [
        github("samples-4415c09.tar.gz", "SaschaWillems/Vulkan", "4415c09b08f3042d12c018944cc6641e1cca07d3",
               "5268c67d6073e7ff7f51dae7892fc60e510585326b3beaf5657f4d3fb1c4e045"),
        # The samples' submodules, at the commits the pinned tree records.
        github("glm-1ad55c5.tar.gz", "g-truc/glm", "1ad55c5016339b83b7eec98c31007e0aee57d2bf",
               "cec07d19a13df44030d0a3fac920303aa3bb72add52a3b80bfeb3187e71d7015", "external/glm"),
        github("samples-assets-a27c0e5.tar.gz", "SaschaWillems/Vulkan-Assets", "a27c0e584434d59b7c7a714e9180eefca6f0ec4b",
               "9453277c5708637f8b681a7d4dcd2d49fd40d4de7adfe01963293715fcec528a", "assets"),
    ],
    "cts": [
        github("vk-gl-cts-1.4.7.1.tar.gz", "KhronosGroup/VK-GL-CTS", "refs/tags/vulkan-cts-1.4.7.1",
               "2071468a8509528b030c5fc54dbad7f4645bb95c4ccda198e01c722372793462"),
        # external/fetch_sources.py's packages, each in external/<name>/src as it puts
        # them; libpng's hash is the one it pins. Left out: zlib, whose pinned 1.2.13
        # does not compile against the macOS 26 SDK (zutil.h defines fdopen as NULL),
        # so the build uses the SDK's; the validation layers and RenderDoc header
        # (optional); the Vulkan video sources (the CTS disables video tests on
        # macOS); and Vulkan-Docs (the generated framework sources are checked in).
        # VulkanSC-pcutil is only built for Vulkan SC, but configuring requires it.
        github("libpng-1.6.50.tar.gz", "pnggroup/libpng", "refs/tags/v1.6.50",
               "71158e53cfdf2877bc99bcab33641d78df3f48e6e0daad030afe9cb8c031aa46", "external/libpng/src",
               copies=[("scripts/pnglibconf.h.prebuilt", "pnglibconf.h")]),
        github("spirv-tools-1d0401c.tar.gz", "KhronosGroup/SPIRV-Tools", "1d0401cd2b68ae34cda9ff625bedd1be4ed6214a",
               "9c4c7151a5a07d5e920f5a0a5db2486014fa52af80b29f27d20e4ea63bdf3983", "external/spirv-tools/src"),
        github("glslang-2ff6f60.tar.gz", "KhronosGroup/glslang", "2ff6f609379ce43c4291c732cf6a19dd2461a680",
               "7e282507c4e1ab0ebd0b363f184c2fc45589f11b1e2958d42133e314fa686359", "external/glslang/src"),
        github("spirv-headers-cb42dec.tar.gz", "KhronosGroup/SPIRV-Headers", "cb42dec3830d3ac67fa449ecdc0c0f73d5e74498",
               "117010e525fe36b1ce006e0e58a6e0a3b415aabc9179d912b92737f41f3f994f", "external/spirv-headers/src"),
        github("amber-c9f1e28.tar.gz", "google/amber", "c9f1e2871ccbb0b0564c4a33e359801144f6b7c1",
               "2fbd46f7121ad1de8fe0382f5d05d753e56e0f5003bba66a98e52366f302f4fc", "external/amber/src"),
        github("jsoncpp-89e2973.tar.gz", "open-source-parsers/jsoncpp", "89e2973c754a9c02a49974d839779b151e95afd6",
               "fbdcd9beff428968710f339b15ae3911e295a5a71da0cbadbdd631d7a5aeaaee", "external/jsoncpp/src"),
        github("vulkansc-pcutil-f67d9e8.tar.gz", "KhronosGroup/VulkanSC-pcutil", "f67d9e8e1c04f179ebeb837d21ab06192ad43fa0",
               "a6fc530ab5878033f6c4be3563cc377ae8e253b04c56d4c8100c0bde78274036", "external/vulkansc-pcutil/src"),
    ],
    "api-dump": [
        github("lunarg-vulkantools-1.4.341.0.tar.gz", "LunarG/VulkanTools", "refs/tags/vulkan-sdk-1.4.341.0",
               "44c02879bcabfca090aaab7cff16e87af23dc172da9330e74ce57451d1a0d664"),
        # Header-only; VulkanTools' CMake requires it even when only layers are built.
        github("valijson-1.0.2.tar.gz", "tristanpenman/valijson", "refs/tags/v1.0.2",
               "35d86e54fc727f1265226434dc996e33000a570f833537a25c8b702b0b824431", "external/valijson"),
    ],
}

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("names", nargs="*", metavar="name", help=f"sources to fetch: {', '.join(SOURCES)} (default: all)")
args = parser.parse_args()
if unknown := [name for name in args.names if name not in SOURCES]:
    parser.error(f"unknown source {', '.join(unknown)}; choose from {', '.join(SOURCES)}")


def digest(path):
    hash = hashlib.sha256()
    with open(path, "rb") as file:
        while block := file.read(1 << 20):
            hash.update(block)
    return hash.hexdigest()


def download(archive, address, expected):
    """The archive in build/third_party/download, downloaded unless a copy with the
    expected hash is there already."""
    path = downloads / archive
    if path.is_file() and digest(path) == expected:
        return path
    downloads.mkdir(parents=True, exist_ok=True)
    print(f"  downloading {address}")
    partial = path.with_name(path.name + ".partial")
    with urllib.request.urlopen(address, timeout=60) as response, open(partial, "wb") as file:
        shutil.copyfileobj(response, file, 1 << 20)
    actual = digest(partial)
    if actual != expected:
        partial.unlink()
        sys.exit(f"fetch: {archive} has SHA-256 {actual}, expected {expected}")
    partial.replace(path)
    return path


def without_top(member, path):
    """Drops the archive's top directory (`<repository>-<revision>/`), then applies the
    data filter, which refuses absolute paths, links out of the tree and special files.
    Symbolic links to absolute paths, which point into the author's machine, are left
    out and named."""
    _, _, name = member.name.partition("/")
    if not name:
        return None
    if member.issym() and member.linkname.startswith("/"):
        print(f"  left out {name}, a link to {member.linkname}")
        return None
    changes = {"name": name}
    if member.islnk():
        changes["linkname"] = member.linkname.partition("/")[2]
    return tarfile.data_filter(member.replace(**changes, deep=False), path)


def fetch(name):
    tree = third_party / name
    pins = [{"url": address, "sha256": sha256, "path": at, "copies": [list(c) for c in copies]}
            for _, address, sha256, at, copies in SOURCES[name]]
    stamp = tree / stamp_name
    if stamp.is_file() and json.loads(stamp.read_text()) == pins:
        print(f"{name}: up to date in {tree.relative_to(root)}")
        return
    print(f"{name}:")
    archives = [download(archive, address, sha256) for archive, address, sha256, _, _ in SOURCES[name]]
    staging = tree.with_name(name + ".partial")
    shutil.rmtree(staging, ignore_errors=True)
    for archive, (*_, at, copies) in zip(archives, SOURCES[name]):
        destination = staging / at
        destination.mkdir(parents=True, exist_ok=True)
        with tarfile.open(archive) as source:
            source.extractall(destination, filter=without_top)
        for origin, target in copies:
            shutil.copyfile(destination / origin, destination / target)
    (staging / stamp_name).write_text(json.dumps(pins, indent=1) + "\n")
    shutil.rmtree(tree, ignore_errors=True)
    staging.rename(tree)
    print(f"  unpacked into {tree.relative_to(root)}")


for name in args.names or SOURCES:
    fetch(name)
