#!/usr/bin/env python3
"""In-memory branch integrator and rebaser using git merge-tree and git replay."""

from __future__ import annotations

import argparse
import fnmatch
import os
import subprocess
import sys
import tomllib
from collections.abc import Sequence
from collections.abc import Set as AbstractSet
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class Config:
    base_ref: str
    integration_branch: str
    include_prefixes: tuple[str, ...]
    exclude: tuple[str, ...]
    merge_only: tuple[str, ...]
    remote: str = "origin"


def run(
    cmd: Sequence[str],
    cwd: Path,
    *,
    check: bool = True,
    input_text: str | None = None,
) -> str:
    res = subprocess.run(
        cmd,
        cwd=cwd,
        input=input_text,
        text=True,
        capture_output=True,
        check=False,
    )
    if check and res.returncode != 0:
        msg = f"Command failed ({res.returncode}): {' '.join(cmd)}"
        if res.stdout:
            msg += f"\n--- stdout ---\n{res.stdout.strip()}"
        if res.stderr:
            msg += f"\n--- stderr ---\n{res.stderr.strip()}"
        raise RuntimeError(msg)
    return res.stdout.strip() if res.stdout else ""


def ref_exists(repo: Path, ref: str) -> bool:
    res = subprocess.run(
        ["git", "rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"],
        cwd=repo,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return res.returncode == 0


def is_ancestor(repo: Path, ancestor: str, descendant: str) -> bool:
    res = subprocess.run(
        ["git", "merge-base", "--is-ancestor", ancestor, descendant],
        cwd=repo,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return res.returncode == 0


def ensure_local_branch(repo: Path, name: str, remote: str = "origin") -> None:
    if ref_exists(repo, f"refs/heads/{name}"):
        return
    if ref_exists(repo, f"refs/remotes/{remote}/{name}"):
        run(["git", "update-ref", f"refs/heads/{name}", f"refs/remotes/{remote}/{name}"], cwd=repo)
        return
    raise RuntimeError(f"Branch '{name}' does not exist locally or on '{remote}'")


def load_config(path: Path) -> Config:
    with path.open("rb") as f:
        data = tomllib.load(f)

    def str_list(key: str, default: Sequence[str] = ()) -> tuple[str, ...]:
        raw = data.get(key, list(default))
        if not isinstance(raw, list) or not all(isinstance(x, str) for x in raw):
            raise TypeError(f"Config '{key}' in {path} must be a list of strings")
        return tuple(raw)

    base_ref = data.get("base_ref", "upstream/base")
    integration = data.get("integration_branch", "lab/integration")
    remote = data.get("remote", "origin")
    if not isinstance(base_ref, str) or not isinstance(integration, str) or not isinstance(remote, str):
        raise TypeError(f"Invalid string config in {path}")

    return Config(
        base_ref=base_ref,
        integration_branch=integration,
        include_prefixes=str_list("include_prefixes"),
        exclude=str_list("exclude"),
        merge_only=str_list("merge_only"),
        remote=remote,
    )


def discover_branches(
    repo: Path,
    cfg: Config,
    *,
    skip: AbstractSet[str] = frozenset(),
) -> list[str]:
    raw_refs = run(
        [
            "git",
            "for-each-ref",
            "--format=%(refname)",
            "refs/heads/",
            f"refs/remotes/{cfg.remote}/",
        ],
        cwd=repo,
    ).splitlines()

    remote_prefix = f"refs/remotes/{cfg.remote}/"
    reserved = {cfg.base_ref, cfg.integration_branch, *cfg.merge_only, *skip}
    candidates: set[str] = set()
    for ref in raw_refs:
        if ref.startswith("refs/heads/"):
            name = ref[len("refs/heads/"):]
        elif ref.startswith(remote_prefix):
            name = ref[len(remote_prefix):]
            if name == "HEAD":
                continue
        else:
            continue

        if name in reserved:
            continue
        if not any(name.startswith(p) for p in cfg.include_prefixes):
            continue
        if any(fnmatch.fnmatch(name, pat) for pat in cfg.exclude):
            continue
        candidates.add(name)

    ordered = sorted(candidates)
    for name in ordered:
        ensure_local_branch(repo, name, cfg.remote)
    return ordered


def leaf_branches(repo: Path, branches: Sequence[str]) -> list[str]:
    tips = {b: run(["git", "rev-parse", f"refs/heads/{b}^{{commit}}"], cwd=repo) for b in branches}
    leaves: list[str] = []
    for b in branches:
        tip = tips[b]
        strictly_contained = any(
            other != b and tips[other] != tip and is_ancestor(repo, tip, tips[other])
            for other in branches
        )
        if not strictly_contained:
            leaves.append(b)
    return leaves


def update_branch_ref(repo: Path, branch: str, sha: str) -> None:
    current = run(
        ["git", "symbolic-ref", "--quiet", "--short", "HEAD"],
        cwd=repo,
        check=False,
    )
    if current == branch:
        run(["git", "reset", "--hard", sha], cwd=repo)
    else:
        run(["git", "update-ref", f"refs/heads/{branch}", sha], cwd=repo)


def weave_in_memory(
    repo: Path,
    cfg: Config,
    *,
    apply_ref: bool,
    extra_branches: Sequence[str] = (),
    skip: AbstractSet[str] = frozenset(),
) -> tuple[str, list[str]]:
    ensure_local_branch(repo, cfg.base_ref, cfg.remote)
    discovered = discover_branches(repo, cfg, skip=skip)
    leaves = leaf_branches(repo, discovered)

    to_merge: list[str] = list(leaves)
    for eb in extra_branches:
        ensure_local_branch(repo, eb, cfg.remote)
        if eb not in to_merge and eb not in cfg.merge_only:
            to_merge.append(eb)
    for mb in cfg.merge_only:
        ensure_local_branch(repo, mb, cfg.remote)
        to_merge.append(mb)

    cur = run(["git", "rev-parse", f"refs/heads/{cfg.base_ref}^{{commit}}"], cwd=repo)
    merged: list[str] = []
    for name in to_merge:
        tip = run(["git", "rev-parse", f"refs/heads/{name}^{{commit}}"], cwd=repo)
        if is_ancestor(repo, tip, cur):
            continue
        print(f"  merging {name} ...")
        tree = run(["git", "merge-tree", "--write-tree", "--no-messages", cur, tip], cwd=repo)
        cur = run(
            [
                "git",
                "commit-tree",
                tree,
                "-p",
                cur,
                "-p",
                tip,
                "-m",
                f"Merge branch '{name}' into {cfg.integration_branch}",
            ],
            cwd=repo,
        )
        merged.append(name)

    if apply_ref:
        update_branch_ref(repo, cfg.integration_branch, cur)
    return cur, merged


def cmd_rebase(
    repo: Path,
    cfg: Config,
    new_base: str,
    push_refspecs_file: Path | None,
) -> None:
    ensure_local_branch(repo, cfg.base_ref, cfg.remote)
    if not ref_exists(repo, new_base):
        raise RuntimeError(f"Target base ref '{new_base}' does not exist")

    old_base_sha = run(["git", "rev-parse", f"refs/heads/{cfg.base_ref}^{{commit}}"], cwd=repo)
    new_base_sha = run(["git", "rev-parse", f"{new_base}^{{commit}}"], cwd=repo)

    discovered = discover_branches(repo, cfg)
    leaves = [
        b
        for b in leaf_branches(repo, discovered)
        if not is_ancestor(repo, f"refs/heads/{b}", old_base_sha)
    ]

    refspecs: list[str] = []
    dropped: set[str] = set()
    if old_base_sha == new_base_sha:
        print(f"{cfg.base_ref} is already at {new_base} ({new_base_sha[:12]}).")
    else:
        print(f"Replaying {len(leaves)} leaf branch(es) from {old_base_sha[:12]} -> {new_base} ({new_base_sha[:12]})")
        update_lines: list[str] = [f"update refs/heads/{cfg.base_ref} {new_base_sha} {old_base_sha}"]
        refspecs.append(f"refs/heads/{cfg.base_ref}:refs/heads/{cfg.base_ref}")

        if leaves:
            ranges = [f"{old_base_sha}..refs/heads/{b}" for b in leaves]
            replay_out = run(
                [
                    "git",
                    "replay",
                    "--contained",
                    "--onto",
                    new_base_sha,
                    "--ref-action=print",
                    *ranges,
                ],
                cwd=repo,
            )
            for line in replay_out.splitlines():
                parts = line.split()
                if len(parts) != 4 or parts[0] != "update":
                    continue
                _, ref, new_sha, old_sha = parts
                if not ref.startswith("refs/heads/"):
                    continue
                branch = ref[len("refs/heads/"):]
                if new_sha == new_base_sha:
                    print(f"  [drop] {branch}: all commits present in {new_base}")
                    dropped.add(branch)
                    update_lines.append(f"delete {ref} {old_sha}")
                    refspecs.append(f":{ref}")
                else:
                    print(f"  [replayed] {branch} -> {new_sha[:12]}")
                    update_lines.append(line)
                    refspecs.append(f"{ref}:{ref}")

        run(["git", "update-ref", "--stdin"], cwd=repo, input_text="\n".join(update_lines) + "\n")

    woven_sha, merged = weave_in_memory(repo, cfg, apply_ref=True, skip=dropped)
    refspecs.append(f"refs/heads/{cfg.integration_branch}:refs/heads/{cfg.integration_branch}")
    print(f"Updated {cfg.integration_branch} -> {woven_sha[:12]} ({len(merged)} branches merged)")

    if push_refspecs_file is not None:
        push_refspecs_file.write_text("\n".join(refspecs) + "\n")


def cmd_status(repo: Path, cfg: Config) -> None:
    ensure_local_branch(repo, cfg.base_ref, cfg.remote)
    discovered = discover_branches(repo, cfg)
    leaves = set(leaf_branches(repo, discovered))
    base_sha = run(["git", "rev-parse", f"refs/heads/{cfg.base_ref}^{{commit}}"], cwd=repo)
    print(f"Base: {cfg.base_ref} ({base_sha[:12]})")
    print(f"Discovered branches ({len(discovered)}):")
    for b in discovered:
        role = "leaf" if b in leaves else "stacked"
        print(f"  [{role}] {b}")
    if ref_exists(repo, f"refs/heads/{cfg.integration_branch}"):
        log = run(
            [
                "git",
                "log",
                "--first-parent",
                "--oneline",
                f"refs/heads/{cfg.base_ref}..refs/heads/{cfg.integration_branch}",
            ],
            cwd=repo,
        )
        if log:
            print(f"\n{cfg.integration_branch}:\n{log}")


def parse_args(argv: Sequence[str], default_config: Path) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="ci/integrate.py",
        description="In-memory branch integrator and rebaser using git replay and git merge-tree.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    for cmd_name in ("verify", "apply"):
        p = sub.add_parser(cmd_name)
        p.add_argument("--config", type=Path, default=default_config)
        p.add_argument("--extra-branch", action="append", default=[])

    p_rebase = sub.add_parser("rebase")
    p_rebase.add_argument("new_base")
    p_rebase.add_argument("--config", type=Path, default=default_config)
    p_rebase.add_argument("--push-refspecs-file", type=Path, default=None)

    p_status = sub.add_parser("status")
    p_status.add_argument("--config", type=Path, default=default_config)

    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> None:
    repo = Path(run(["git", "rev-parse", "--show-toplevel"], cwd=Path.cwd()))
    env_cfg = os.environ.get("INTEGRATE_CONFIG")
    default_config = Path(env_cfg) if env_cfg else repo / "ci" / "integrate.toml"
    args = parse_args(sys.argv[1:] if argv is None else argv, default_config)
    cfg = load_config(args.config)

    if args.command == "verify":
        sha, merged = weave_in_memory(repo, cfg, apply_ref=False, extra_branches=args.extra_branch)
        print(f"Dry-run integration succeeded ({sha[:12]}, {len(merged)} branches merged)")
    elif args.command == "apply":
        sha, merged = weave_in_memory(repo, cfg, apply_ref=True, extra_branches=args.extra_branch)
        print(f"Updated {cfg.integration_branch} -> {sha[:12]} ({len(merged)} branches merged)")
    elif args.command == "rebase":
        cmd_rebase(repo, cfg, args.new_base, args.push_refspecs_file)
    elif args.command == "status":
        cmd_status(repo, cfg)
    else:
        raise RuntimeError(f"Unknown subcommand '{args.command}'")


if __name__ == "__main__":
    main()
