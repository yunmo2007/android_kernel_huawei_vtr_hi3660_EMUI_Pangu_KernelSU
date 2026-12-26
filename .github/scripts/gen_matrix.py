#!/usr/bin/env python3
"""Generate the build matrix for the Pangu kernel CI workflow.

The workflow passes workflow_dispatch inputs as environment variables (the
`github.event.inputs` strings). A scheduled run has no inputs and uses the
defaults documented in README.md: build_mode=全量, all three KSU targets,
include_resukisu=false, and all feature checkboxes off.

Matrix layout: one job per (device, target, variant). Variant names are
`KSU`, `KSU+SUSFS`, `KSU+KPM`, `KSU+SUSFS+KPM` or `stock`.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SOURCE_CONFIG = REPO_ROOT / ".github" / "ksu-sources.json"

BUILD_MODES = ("全量", "原始", "KSU")
DEVICES = ("V9", "P10")
STOCK_TARGET = "stock"
KSU_SELECTABLE_TARGETS = ("bakasu", "sukisu", "kernelsu-next")
TARGET_FLAG = {
    "bakasu": "KSU_BAKASU",
    "sukisu": "KSU_SUKISU",
    "kernelsu-next": "KSU_KSUNEXT",
}
SUSFS_TARGETS = frozenset({"bakasu", "sukisu", "kernelsu-next"})
KPM_TARGETS = frozenset({"sukisu"})

# KPM is blocked on this Linux 4.9 kernel. Keep this false until the KPM
# kernel-side support/overlays and the *_KPM defconfigs are validated. The
# matrix code below already knows how to emit the KPM combinations.
KPM_ENABLED = False

STOCK_DEFCONFIGS = {
    "V9": "Pangu_V9_defconfig",
    "P10": "Old_Pangu_P10_defconfig",
}


def warn(warnings: list[str], message: str) -> None:
    if message not in warnings:
        warnings.append(message)
        print(f"::warning::{message}")


def env_bool(name: str, default: bool) -> bool:
    raw = os.environ.get(name)
    if raw is None or raw.strip() == "":
        return default
    value = raw.strip().lower()
    if value in ("true", "1", "yes", "y", "on"):
        return True
    if value in ("false", "0", "no", "n", "off"):
        return False
    raise SystemExit(f"::error::{name} must be a boolean, got {raw!r}")


def variant_name(susfs: bool, kpm: bool) -> str:
    parts = ["KSU"]
    if susfs:
        parts.append("SUSFS")
    if kpm:
        parts.append("KPM")
    return "+".join(parts)


def defconfig_for(device: str, target: str, susfs: bool, kpm: bool) -> str:
    if target == STOCK_TARGET:
        return STOCK_DEFCONFIGS[device]
    if target in ("bakasu", "sukisu"):
        name = f"Pangu_{device}_KSU_SUKI_{'S' if susfs else 'N'}"
        if kpm:
            if target != "sukisu":
                raise SystemExit(
                    f"::error::KPM is only mapped for SukiSU, not {target!r}"
                )
            name += "_KPM"
        return name + "_defconfig"
    if target == "kernelsu-next":
        if kpm:
            raise SystemExit("::error::KPM is only mapped for SukiSU")
        return f"Pangu_{device}_KSU_NEXT_{'S' if susfs else 'N'}_defconfig"
    if target == "resukisu":
        if susfs or kpm:
            raise SystemExit("::error::ReSukiSU is KSU-only in this workflow")
        return f"Pangu_{device}_RKSU_N_defconfig"
    raise SystemExit(f"::error::Unknown target {target!r}")


def load_sources() -> dict:
    try:
        data = json.loads(SOURCE_CONFIG.read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise SystemExit(
            f"::error::Missing {SOURCE_CONFIG.relative_to(REPO_ROOT)}"
        ) from None
    except json.JSONDecodeError as exc:
        raise SystemExit(
            f"::error::Invalid JSON in {SOURCE_CONFIG.relative_to(REPO_ROOT)}: {exc}"
        ) from None
    targets = data.get("targets")
    if not isinstance(targets, dict):
        raise SystemExit("::error::ksu-sources.json requires a 'targets' object")
    return targets


def resolve_source(
    target: str, susfs: bool, sources: dict, warnings: list[str]
) -> dict:
    info = sources.get(target)
    if not isinstance(info, dict):
        raise SystemExit(
            f"::error::.github/ksu-sources.json has no target entry for {target!r}"
        )

    selected = info
    override = info.get("susfs_source") if susfs else None
    if override is not None:
        if not isinstance(override, dict):
            raise SystemExit(
                f"::error::{target}.susfs_source must be an object or null"
            )
        selected = override

    repo = selected.get("repo") or info.get("repo")
    branch = selected.get("branch") or info.get("branch")
    clone_dir = selected.get("clone_dir") or info.get("clone_dir")
    if not repo or not isinstance(repo, str) or "/" not in repo:
        raise SystemExit(f"::error::{target}: 'repo' must look like owner/name")
    if not branch or not isinstance(branch, str):
        raise SystemExit(f"::error::{target}: 'branch' is required")
    if (
        not clone_dir
        or not isinstance(clone_dir, str)
        or clone_dir in (".", "..")
        or any(part in ("", ".", "..") for part in clone_dir.split("/"))
    ):
        raise SystemExit(f"::error::{target}: unsafe or missing 'clone_dir'")

    if target == "kernelsu-next" and susfs and override is None:
        warn(
            warnings,
            "KernelSU-Next + SUSFS is using the base KernelSU-Next source because "
            "susfs_source is missing from .github/ksu-sources.json; the resulting "
            "kernel will not have SUSFS support.",
        )

    if override is not None:
        susfs_version = override.get("susfs_version") or ""
    else:
        susfs_version = info.get("susfs_version") or ""
    return {
        "repo": repo,
        "branch": branch,
        "clone_dir": clone_dir,
        "susfs_version": str(susfs_version) if susfs else "",
    }


def all_feature_combos(target: str) -> list[tuple[bool, bool]]:
    susfs_options = (False, True) if target in SUSFS_TARGETS else (False,)
    kpm_options = (
        (False, True)
        if KPM_ENABLED and target in KPM_TARGETS
        else (False,)
    )
    return [
        (susfs, kpm) for kpm in kpm_options for susfs in susfs_options
    ]


def add_variant(
    entries: list[dict],
    target: str,
    susfs: bool,
    kpm: bool,
    sources: dict,
    warnings: list[str],
) -> None:
    if target == STOCK_TARGET:
        variant, slug = "stock", "stock"
        source = {
            "repo": "",
            "branch": "",
            "clone_dir": "",
            "susfs_version": "",
        }
    else:
        variant = variant_name(susfs, kpm)
        slug = variant.replace("+", "-")
        source = resolve_source(target, susfs, sources, warnings)

    for device in DEVICES:
        defconfig = defconfig_for(device, target, susfs, kpm)
        defconfig_path = (
            REPO_ROOT / "arch" / "arm64" / "configs" / defconfig
        )
        if not defconfig_path.is_file():
            raise SystemExit(
                "::error::Missing defconfig "
                f"arch/arm64/configs/{defconfig} for {device}/{target}/{variant}"
            )
        entries.append(
            {
                "device": device,
                "target": target,
                "variant": variant,
                "variant_slug": slug,
                "defconfig": defconfig,
                "susfs": susfs,
                "kpm": kpm,
                "susfs_version": source["susfs_version"],
                "ksu_repo": source["repo"],
                "ksu_branch": source["branch"],
                "ksu_clone_dir": source["clone_dir"],
            }
        )


def write_summary(
    path: str,
    event: str,
    mode: str,
    entries: list[dict],
    notes: list[str],
    warnings: list[str],
) -> None:
    lines = [
        "## Pangu CI build matrix",
        "",
        f"- Trigger: `{event}`",
        f"- Build mode: `{mode}`",
        f"- Jobs: {len(entries)}",
        "",
    ]
    lines.extend(f"- {note}" for note in notes)
    if warnings:
        lines.extend(["", "### Warnings", ""])
        lines.extend(f"- {warning}" for warning in warnings)
    lines.extend(
        [
            "",
            "### Jobs",
            "",
            "| Device | Target | Variant | Defconfig | KSU source |",
            "| --- | --- | --- | --- | --- |",
        ]
    )
    for entry in entries:
        source = (
            f"`{entry['ksu_repo']}@{entry['ksu_branch']}`"
            if entry["ksu_repo"]
            else "-"
        )
        lines.append(
            f"| {entry['device']} | {entry['target']} | {entry['variant']} | "
            f"`{entry['defconfig']}` | {source} |"
        )
    with open(path, "a", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Generate the Pangu kernel build matrix (JSON)."
    )
    parser.add_argument(
        "--output",
        required=True,
        help="path of the matrix JSON file to write",
    )
    args = parser.parse_args()

    event = os.environ.get("EVENT_NAME", "").strip()
    warnings: list[str] = []
    notes: list[str] = []

    if event == "schedule":
        mode = "全量"
        include_resukisu = False
        selected_targets = {target: True for target in KSU_SELECTABLE_TARGETS}
        susfs = False
        kpm = False
        rekernel = False
        droidspace = False
    elif event == "workflow_dispatch":
        raw_mode = os.environ.get("BUILD_MODE", "").strip()
        mode = raw_mode or "全量"
        include_resukisu = env_bool("INCLUDE_RESUKISU", False)
        selected_targets = {
            target: env_bool(TARGET_FLAG[target], True)
            for target in KSU_SELECTABLE_TARGETS
        }
        susfs = env_bool("SUSFS", False)
        kpm = env_bool("KPM", False)
        rekernel = env_bool("REKERNEL", False)
        droidspace = env_bool("DROIDSPACE", False)
    else:
        raise SystemExit(
            "::error::EVENT_NAME must be 'workflow_dispatch' or 'schedule'"
        )

    if mode not in BUILD_MODES:
        raise SystemExit(
            f"::error::Invalid build_mode {mode!r}; expected one of "
            f"{' / '.join(BUILD_MODES)}"
        )

    if rekernel:
        warn(
            warnings,
            "ReKernel is a reserved placeholder and is not integrated yet; "
            "the checkbox has no effect.",
        )
    if droidspace:
        warn(
            warnings,
            "DroidSpace is a reserved placeholder and is not integrated yet; "
            "the checkbox has no effect.",
        )

    sources = load_sources()
    entries: list[dict] = []

    if mode == "原始":
        add_variant(entries, STOCK_TARGET, False, False, sources, warnings)
        notes.append(
            "原始 mode: stock V9 + P10 only; all KSU target, feature, and "
            "include_resukisu inputs are ignored."
        )
    elif mode == "全量":
        add_variant(entries, STOCK_TARGET, False, False, sources, warnings)
        for target in KSU_SELECTABLE_TARGETS:
            for combo_susfs, combo_kpm in all_feature_combos(target):
                add_variant(
                    entries,
                    target,
                    combo_susfs,
                    combo_kpm,
                    sources,
                    warnings,
                )
        if include_resukisu:
            add_variant(
                entries, "resukisu", False, False, sources, warnings
            )
        notes.append(
            "全量 mode: stock plus every supported KSU feature combination; "
            "target and SUSFS/KPM checkboxes are ignored (ReSukiSU follows "
            "include_resukisu)."
        )
        if not KPM_ENABLED:
            warn(
                warnings,
                "KPM is blocked on Linux 4.9 (KPM_ENABLED=false in "
                "gen_matrix.py); KPM feature combinations are skipped.",
            )
    else:  # KSU
        if kpm:
            if not KPM_ENABLED:
                warn(
                    warnings,
                    "KPM is blocked on Linux 4.9 (KPM_ENABLED=false in "
                    "gen_matrix.py); selected KSU variants are built without KPM.",
                )
            elif not selected_targets["sukisu"]:
                warn(
                    warnings,
                    "KPM only applies to SukiSU; no KPM variant will be built "
                    "for the selected targets.",
                )
        if susfs and not any(
            enabled and target in SUSFS_TARGETS
            for target, enabled in selected_targets.items()
        ):
            warn(
                warnings,
                "SUSFS is checked but no selected KSU target supports it "
                "(ReSukiSU is KSU-only); no SUSFS variant will be built.",
            )
        for target in KSU_SELECTABLE_TARGETS:
            if not selected_targets[target]:
                continue
            use_susfs = susfs and target in SUSFS_TARGETS
            use_kpm = kpm and KPM_ENABLED and target in KPM_TARGETS
            add_variant(
                entries, target, use_susfs, use_kpm, sources, warnings
            )
        if include_resukisu:
            add_variant(
                entries, "resukisu", False, False, sources, warnings
            )
        notes.append(
            "KSU mode: one variant per selected target using all checked, "
            "applicable extensions; KSU-only when none apply."
        )
        if not entries:
            raise SystemExit(
                "::error::KSU mode selected no targets; enable at least one of "
                "ksu_bakasu/ksu_sukisu/ksu_ksunext or include_resukisu."
            )

    if not entries:
        raise SystemExit("::error::No build jobs were generated")
    if len(entries) > 256:
        raise SystemExit(
            f"::error::Generated {len(entries)} jobs; GitHub's matrix limit is 256"
        )

    keys = [(e["device"], e["target"], e["variant"]) for e in entries]
    if len(keys) != len(set(keys)):
        raise SystemExit("::error::Duplicate (device, target, variant) jobs generated")

    if event == "schedule":
        notes.insert(
            0,
            "Triggered by schedule (no inputs); defaults to 全量, no ReSukiSU, "
            "and all feature checkboxes off. Schedule runs use the repository "
            "default branch (per GitHub mechanics).",
        )

    output_path = Path(args.output)
    output_path.write_text(
        json.dumps({"include": entries}, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )

    print(f"build_mode={mode} jobs={len(entries)}")
    for entry in entries:
        print(
            f"  {entry['device']} {entry['target']} {entry['variant']} "
            f"defconfig={entry['defconfig']}"
        )

    summary_path = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary_path:
        write_summary(
            summary_path, event, mode, entries, notes, warnings
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
