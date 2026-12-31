#!/usr/bin/env python3
"""Compare a Vulkan device's capabilities with a requirements profile.

The device's capabilities come from `vulkaninfo --json` (a profile document of its own); the
requirements from a Vulkan Profiles document such as LunarG's minimum requirements
(VP_LUNARG_minimum_requirements_1_0 to _1_3). Each limit is compared as vk.xml's `limittype`
says: `max` limits must reach the requirement, `min` limits must not exceed it, bitmasks must
hold its bits, ranges must cover it, and `exact`/`noauto` values must equal it. Features the
requirement turns on must be on. Structures are matched by name without vendor suffixes
(VkPhysicalDeviceMultiviewFeaturesKHR answers VkPhysicalDeviceMultiviewFeatures).

usage: check_tables.py DEVICE.json REQUIREMENTS.json PROFILE [--registry vk.xml]
Exit status 1 when the device falls short; each shortfall is printed.
"""
import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET

parser = argparse.ArgumentParser()
parser.add_argument("device")
parser.add_argument("requirements")
parser.add_argument("profile")
parser.add_argument("--registry", default="/opt/homebrew/share/vulkan/registry/vk.xml")
args = parser.parse_args()

SUFFIX = re.compile(r"(KHR|EXT|AMD|NV|ARM|INTEL|VALVE|QCOM|HUAWEI|MESA|IMG|GOOGLE)$")


def base_name(name):
    return SUFFIX.sub("", name)


# Each structure's members' limit types, by base structure name.
limit_types = {}
for struct in ET.parse(args.registry).getroot().iter("type"):
    if struct.get("category") != "struct" or not struct.get("name"):
        continue
    members = {}
    for member in struct.findall("member"):
        name = member.find("name")
        if name is not None and member.get("limittype"):
            members[name.text] = member.get("limittype")
    limit_types[base_name(struct.get("name"))] = members

requirements = json.load(open(args.requirements))
device_doc = json.load(open(args.device))
device = {}
for capability in device_doc["capabilities"].values():
    for kind in ("features", "properties"):
        for struct, values in capability.get(kind, {}).items():
            device.setdefault(kind, {}).setdefault(base_name(struct), {}).update(values)


def compare(path, kind, struct, want, have, shortfalls):
    """Compares a required value with the device's, recursing into nested structures."""
    if isinstance(want, dict):
        for key, value in want.items():
            inner = limit_types.get(base_name(struct), {}).get(key) if not isinstance(value, dict) else None
            nested = struct if not isinstance(value, dict) else {"limits": "VkPhysicalDeviceLimits",
                                                                  "sparseProperties": "VkPhysicalDeviceSparseProperties"}.get(key, struct)
            if not isinstance(have, dict) or key not in have:
                shortfalls.append(f"{path}.{key}: not reported")
                continue
            if isinstance(value, dict):
                compare(f"{path}.{key}", kind, nested, value, have[key], shortfalls)
            else:
                check(f"{path}.{key}", kind, inner, value, have[key], shortfalls)
        return
    check(path, kind, None, want, have, shortfalls)


def as_bits(value):
    if isinstance(value, list):
        return {v for v in value}
    return {value}


def check(path, kind, limit, want, have, shortfalls):
    if kind == "features":
        if want and not have:
            shortfalls.append(f"{path}: required, reported off")
        return
    if limit in ("bitmask",):
        missing = as_bits(want) - as_bits(have)
        if missing:
            shortfalls.append(f"{path}: lacks {sorted(missing)}")
    elif limit == "range" and isinstance(want, list):
        if not (have[0] <= want[0] and have[1] >= want[1]):
            shortfalls.append(f"{path}: {have} does not cover {want}")
    elif limit in ("max", "min") and isinstance(want, list):
        for k, (w, h) in enumerate(zip(want, have)):
            if (limit == "max" and h < w) or (limit == "min" and h > w):
                shortfalls.append(f"{path}[{k}]: {h}, required {'at least' if limit == 'max' else 'at most'} {w}")
    elif limit == "max":
        if have < want:
            shortfalls.append(f"{path}: {have}, required at least {want}")
    elif limit == "min":
        if have > want:
            shortfalls.append(f"{path}: {have}, required at most {want}")
    elif limit in ("exact", "noauto", None):
        if have != want and limit is not None:
            shortfalls.append(f"{path}: {have}, required {want}")
        elif limit is None and isinstance(want, bool) and want and not have:
            shortfalls.append(f"{path}: required, reported off")
    # Other limit types (pot, mul, struct) are not compared.


profile = requirements["profiles"][args.profile]
shortfalls = []
for name in profile["capabilities"]:
    capability = requirements["capabilities"][name]
    for kind in ("features", "properties"):
        for struct, values in capability.get(kind, {}).items():
            have = device.get(kind, {}).get(base_name(struct))
            if have is None:
                shortfalls.append(f"{struct}: not reported")
                continue
            compare(struct, kind, struct, values, have, shortfalls)
for line in shortfalls:
    print(line)
print(f"{args.profile}: {len(shortfalls)} shortfalls")
sys.exit(1 if shortfalls else 0)
