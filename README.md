# `tomfitzhenry/linux` — Kernel Integration Tree

Custom Linux kernel topic branches on top of `torvalds/linux`, integrated into
`lab/integration` using `git replay --contained` and `git merge-tree --write-tree`
([`ci/integrate.py`](ci/integrate.py)).

## Branch Layout

- `upstream/base`: moving branch tracking the current upstream Linus tag (fast-forwarded by weekly rebase CI).
- Topic branches matching `include_prefixes` in [`ci/integrate.toml`](ci/integrate.toml) (`drv/`, `dts/`, `feat/`, `fix/`, `soc/`, `local-`): automatically discovered and integrated into `lab/integration`. Stacked branches are detected via ancestry and replayed together.
- `local-ci`: owns `README.md`, `flake.nix`, `ci/`, and `.github/workflows/`. Merged into `lab/integration` without being rebased.
- `lab/integration`: first-parent `--no-ff` integration branch consumed by downstream machines (`fleet`, `robofleet`, etc.).

## Usage

Enter the dev shell (fast-evaluating `path:./ci` avoids copying the kernel tree into `/nix/store`):

```bash
nix develop path:./ci
```

Integrate all discovered branches into `lab/integration` in-memory:

```bash
./ci/integrate.py verify
./ci/integrate.py apply
./ci/integrate.py status
```

Run the hermetic test suite (`mypy --strict`, `ruff`, and synthetic Git tests):

```bash
nix flake check path:./ci -L
```

Run the kernel DTB, driver, and QEMU boot verification suite:

```bash
nix develop path:./ci --command ./ci/verify-kernel.sh
```

Rebase all topic branches onto a newer Linus tag (drops branches whose commits landed upstream):

```bash
./ci/integrate.py rebase v7.5-rc1 --push-refspecs-file /tmp/push-refspecs.txt
```

## GitHub Actions ([`ci/workflows/`](ci/workflows/))

- [`integrate.yml`](ci/workflows/integrate.yml): runs on pushes and PRs to topic branches and `local-ci`, integrates into `lab/integration`, runs `ci/verify-kernel.sh`, and pushes `lab/integration`.
- [`rebase.yml`](ci/workflows/rebase.yml): weekly Monday 06:00 UTC rebase onto the latest `torvalds/linux` tag; replays all branches, verifies the build, and atomically force-pushes updated refs (and deletes upstreamed branches).
- To activate workflows on GitHub (requires a token with `workflows` scope): copy `ci/workflows/{integrate,rebase}.yml` into `.github/workflows/`, push `local-ci`, and initialize `upstream/base` (`git push origin v7.4-rc3:refs/heads/upstream/base`).
