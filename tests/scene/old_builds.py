"""Builds from before the rename to Tezhip (Kente 2, through commit 03ce6a9), run as baselines.

Such a build names its Vulkan driver manifest KenteVulkan.json (KenteMetal.json before the src/vulkan
frontend), reads KENTE2_ variables, names its adapters "Kente Metal (<GPU>)" and "Kente Vulkan (<GPU>)",
and prints its counts on kente2_ lines. benchmark.py and paired.py run it through these helpers.
"""
import re


def manifest(build):
    """`build`'s Vulkan driver manifest, under the name its commit gave it."""
    for name in ("TezhipVulkan.json", "KenteVulkan.json", "KenteMetal.json"):
        if (build / name).exists():
            return build / name
    return build / "TezhipVulkan.json"


def is_old(manifest_path):
    """Whether the driver of `manifest_path` is from before the rename."""
    return manifest_path is not None and manifest_path.name.startswith("Kente")


def with_old_names(env):
    """`env` with each TEZHIP_ variable also under its KENTE2_ name, for an old build's clients and driver.

    The TEZHIP_ variables stay, as a current client may run an old driver (--baseline-icd). Inherited
    KENTE2_ variables are dropped, so an old build sees only what a current one would.
    """
    old = {key: value for key, value in env.items() if not key.startswith("KENTE2_")}
    for key, value in env.items():
        if key.startswith("TEZHIP_"):
            if key == "TEZHIP_ADAPTER_CONTAINS":
                value = value.replace("Tezhip", "Kente")
            old["KENTE2_" + key.removeprefix("TEZHIP_")] = value
    return old


def count_lines(stderr):
    """`stderr` with an old build's kente2_ count lines named as Tezhip's are."""
    return re.sub(r"^kente2_", "tezhip_", stderr, flags=re.M)
