#!/usr/bin/env python3
"""PreToolUse guard for this project (see CLAUDE.md, section 7).

- Edit/Write/NotebookEdit: deny writes under <project>/.refs/ (read-only reference clones).
- Bash: deny `run-sniper` invocations without an output directory (-d or SNIPER_OUTPUT_DIR),
  since run-sniper otherwise writes sim.* and logs/ into the current directory.
Any other input is allowed (exit 0, no output).
"""
import json
import os
import re
import shlex
import sys


def deny(reason: str) -> None:
    json.dump({"hookSpecificOutput": {"hookEventName": "PreToolUse",
                                      "permissionDecision": "deny",
                                      "permissionDecisionReason": reason}}, sys.stdout)
    sys.exit(0)


def check_path(data: dict) -> None:
    ti = data.get("tool_input", {})
    path = ti.get("file_path") or ti.get("notebook_path")
    if not path:
        return
    root = os.path.realpath(os.environ.get("CLAUDE_PROJECT_DIR") or data.get("cwd") or ".")
    refs = os.path.join(root, ".refs")
    full = os.path.realpath(os.path.join(data.get("cwd") or root, path))
    if full == refs or full.startswith(refs + os.sep):
        deny(".refs/ is read-only (reference clones). Update it only with "
             ".claude/skills/sniper-codebase-investigation/scripts/sync_refs.sh.")


def run_sniper_without_outdir(segment: str) -> bool:
    try:
        words = shlex.split(segment)
    except ValueError:
        words = segment.split()
    env_outdir = False
    i = 0
    while i < len(words) and (re.match(r"^[A-Za-z_][A-Za-z0-9_]*=", words[i]) or words[i] in ("env", "time", "nice", "exec")):
        env_outdir |= words[i].startswith("SNIPER_OUTPUT_DIR=")
        i += 1
    if i >= len(words) or os.path.basename(words[i]) != "run-sniper":
        return False
    opts = []
    for w in words[i + 1:]:
        if w == "--":
            break
        opts.append(w)
    if env_outdir or any(o in ("-h", "--help") for o in opts):
        return False
    return not any(o == "-d" or (o.startswith("-d") and not o.startswith("--")) for o in opts)


def check_bash(data: dict) -> None:
    cmd = data.get("tool_input", {}).get("command", "")
    if "run-sniper" not in cmd or os.environ.get("SNIPER_OUTPUT_DIR"):
        return
    for segment in re.split(r"&&|\|\||[;|&\n()]", cmd):
        if run_sniper_without_outdir(segment.strip()):
            deny("run-sniper without -d writes sim.*, logs/ and telemetry into the current directory. "
                 "Add -d <new dir outside the tree, named by experiment/commit/config>.")


def main() -> None:
    try:
        data = json.load(sys.stdin)
    except (json.JSONDecodeError, ValueError):
        return
    tool = data.get("tool_name", "")
    if tool in ("Edit", "Write", "NotebookEdit", "MultiEdit"):
        check_path(data)
    elif tool == "Bash":
        check_bash(data)


if __name__ == "__main__":
    main()
