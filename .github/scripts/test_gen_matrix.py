#!/usr/bin/env python3
"""Local regression checks for .github/scripts/gen_matrix.py (not run by CI)."""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GEN = ROOT / ".github" / "scripts" / "gen_matrix.py"
INPUTS = {
    "EVENT_NAME",
    "BUILD_MODE",
    "INCLUDE_RESUKISU",
    "KSU_BAKASU",
    "KSU_SUKISU",
    "KSU_KSUNEXT",
    "SUSFS",
    "REKERNEL",
    "DROIDSPACE",
    "GITHUB_STEP_SUMMARY",
}
BASE = {k: v for k, v in os.environ.items() if k not in INPUTS}


def run(name, env, expect_rc=0):
    output = Path(tempfile.mkdtemp()) / "matrix.json"
    proc_env = BASE.copy()
    proc_env["EVENT_NAME"] = env.pop("EVENT_NAME", "workflow_dispatch")
    proc_env.update({k: str(v) for k, v in env.items()})
    proc = subprocess.run(
        [sys.executable, str(GEN), "--output", str(output)],
        cwd=ROOT,
        env=proc_env,
        text=True,
        capture_output=True,
    )
    if proc.returncode != expect_rc:
        print(
            f"FAIL {name}: rc={proc.returncode} expected={expect_rc}\n"
            f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        )
        raise SystemExit(1)
    if expect_rc != 0:
        assert "::error::" in proc.stdout + proc.stderr, name
        print(f"PASS {name}: rc={expect_rc}")
        return None
    entries = json.loads(output.read_text(encoding="utf-8"))["include"]
    for entry in entries:
        expected_name = (
            f"Pangu_{entry['device']}_{entry['target']}_"
            f"{'S' if entry['susfs'] else 'N'}"
        )
        assert entry["build_name"] == expected_name, entry
    assert len({entry["build_name"] for entry in entries}) == len(entries)
    warnings = [
        line[len("::warning::"):]
        for line in proc.stdout.splitlines()
        if line.startswith("::warning::")
    ]
    print(f"PASS {name}: jobs={len(entries)} warnings={len(warnings)}")
    return entries, warnings, proc.stdout


def variants(entries, target):
    return sorted({e["variant"] for e in entries if e["target"] == target})


def targets(entries):
    return sorted({e["target"] for e in entries})


def devices(entries, target, variant):
    return sorted(
        e["device"] for e in entries if e["target"] == target and e["variant"] == variant
    )


entries, warnings, _ = run("schedule", {"EVENT_NAME": "schedule"})
assert len(entries) == 14
assert targets(entries) == ["bakasu", "kernelsu-next", "stock", "sukisu"]
assert variants(entries, "stock") == ["stock"]
assert variants(entries, "bakasu") == ["KSU", "KSU+SUSFS"]
assert variants(entries, "sukisu") == ["KSU", "KSU+SUSFS"]
assert variants(entries, "kernelsu-next") == ["KSU", "KSU+SUSFS"]
assert {
    e["build_name"]
    for e in entries
    if e["device"] == "P10" and e["target"] == "bakasu"
} == {"Pangu_P10_bakasu_N", "Pangu_P10_bakasu_S"}
assert {
    e["build_name"] for e in entries if e["target"] == "stock"
} == {"Pangu_P10_stock_N", "Pangu_V9_stock_N"}
assert devices(entries, "bakasu", "KSU+SUSFS") == ["P10", "V9"]
assert all(
    e["defconfig"].startswith("Pangu_V9_KSU_BAKA_")
    for e in entries
    if e["target"] == "bakasu" and e["device"] == "V9"
)
assert not any("using the base KernelSU-Next source" in w for w in warnings)
assert all(
    e["ksu_repo"] == "sidex15/KernelSU-Next"
    for e in entries
    if e["target"] == "kernelsu-next" and e["susfs"]
)
assert not any("ReKernel" in w or "DroidSpace" in w for w in warnings)

entries, warnings, _ = run(
    "full+resukisu", {"BUILD_MODE": "全量", "INCLUDE_RESUKISU": "true"}
)
assert len(entries) == 16
assert variants(entries, "resukisu") == ["KSU"]
assert devices(entries, "resukisu", "KSU") == ["P10", "V9"]

entries, warnings, _ = run(
    "full-ignores-inputs",
    {
        "BUILD_MODE": "全量",
        "KSU_BAKASU": "false",
        "KSU_SUKISU": "false",
        "KSU_KSUNEXT": "false",
        "SUSFS": "true",
        "REKERNEL": "true",
        "DROIDSPACE": "true",
    },
)
assert len(entries) == 14
assert variants(entries, "bakasu") == ["KSU", "KSU+SUSFS"]
assert any("ReKernel" in w for w in warnings)
assert any("DroidSpace" in w for w in warnings)

entries, warnings, _ = run(
    "stock-ignores-inputs",
    {
        "BUILD_MODE": "原始",
        "INCLUDE_RESUKISU": "true",
        "KSU_BAKASU": "true",
        "KSU_SUKISU": "true",
        "KSU_KSUNEXT": "true",
        "SUSFS": "true",
        "REKERNEL": "true",
        "DROIDSPACE": "true",
    },
)
assert len(entries) == 2
assert targets(entries) == ["stock"]
assert [e["defconfig"] for e in entries] == [
    "Pangu_V9_defconfig",
    "Old_Pangu_P10_defconfig",
]
assert any("ReKernel" in w for w in warnings)

entries, warnings, _ = run(
    "ksu-susfs",
    {
        "BUILD_MODE": "KSU",
        "KSU_BAKASU": "true",
        "KSU_SUKISU": "true",
        "KSU_KSUNEXT": "true",
        "SUSFS": "true",
    },
)
assert len(entries) == 6
assert variants(entries, "bakasu") == ["KSU+SUSFS"]
assert variants(entries, "sukisu") == ["KSU+SUSFS"]
assert variants(entries, "kernelsu-next") == ["KSU+SUSFS"]

entries, warnings, _ = run("ksu-only", {"BUILD_MODE": "KSU"})
assert len(entries) == 6
for target in ("bakasu", "sukisu", "kernelsu-next"):
    assert variants(entries, target) == ["KSU"]

entries, warnings, _ = run(
    "ksu-bakasu-only",
    {
        "BUILD_MODE": "KSU",
        "KSU_BAKASU": "true",
        "KSU_SUKISU": "false",
        "KSU_KSUNEXT": "false",
    },
)
assert len(entries) == 2
assert targets(entries) == ["bakasu"]
assert variants(entries, "bakasu") == ["KSU"]

entries, warnings, _ = run(
    "ksu-resukisu-only",
    {
        "BUILD_MODE": "KSU",
        "KSU_BAKASU": "false",
        "KSU_SUKISU": "false",
        "KSU_KSUNEXT": "false",
        "INCLUDE_RESUKISU": "true",
    },
)
assert len(entries) == 2
assert targets(entries) == ["resukisu"]
assert variants(entries, "resukisu") == ["KSU"]

run(
    "ksu-no-targets",
    {
        "BUILD_MODE": "KSU",
        "KSU_BAKASU": "false",
        "KSU_SUKISU": "false",
        "KSU_KSUNEXT": "false",
    },
    expect_rc=1,
)

entries, warnings, _ = run(
    "ksu-resukisu-features",
    {
        "BUILD_MODE": "KSU",
        "KSU_BAKASU": "false",
        "KSU_SUKISU": "false",
        "KSU_KSUNEXT": "false",
        "INCLUDE_RESUKISU": "true",
        "SUSFS": "true",
    },
)
assert len(entries) == 2
assert targets(entries) == ["resukisu"]
assert any("SUSFS is checked but no selected KSU target supports it" in w for w in warnings)

entries, warnings, _ = run("dispatch-defaults", {})
assert len(entries) == 14
assert targets(entries) == ["bakasu", "kernelsu-next", "stock", "sukisu"]

run("invalid-mode", {"BUILD_MODE": "bogus"}, expect_rc=1)
run("invalid-bool", {"REKERNEL": "maybe"}, expect_rc=1)

entries, warnings, _ = run(
    "ksu-all",
    {
        "BUILD_MODE": "KSU",
        "KSU_BAKASU": "true",
        "KSU_SUKISU": "true",
        "KSU_KSUNEXT": "true",
        "INCLUDE_RESUKISU": "true",
        "SUSFS": "true",
        "REKERNEL": "true",
        "DROIDSPACE": "true",
    },
)
assert len(entries) == 8
assert targets(entries) == ["bakasu", "kernelsu-next", "resukisu", "sukisu"]

print("ALL MATRIX TESTS PASSED")
