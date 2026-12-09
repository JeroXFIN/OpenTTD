# OpenTTD Metro project guidance

## Scope and review

- This is the independent `JeroXFIN/OpenTTD` fork. The Phase 1 audit is pinned to `a7b8908c2ec01407f3b1e114fd6b681935c66c88`.
- Phase 1 is a documentation review. Begin metro implementation only after the maintainer reviews the architecture, initial playable scope, and milestone gates.
- Use [ARCHITECTURE.md](ARCHITECTURE.md) for the audit and design contract and [ROADMAP.md](ROADMAP.md) for the order of work and acceptance fixtures.
- Keep work in this fork and preserve the baseline and existing worktree edits. Upstream submission is outside the project scope.
- Follow [CODINGSTYLE.md](CODINGSTYLE.md) and [COMPILING.md](COMPILING.md). Preserve the license notices and authorship of any code approved for reuse.

## Implementation guardrails

- Keep `TileIndex` a surface coordinate. Give train and rail logic an explicit layer-aware location. Pass the full location through movement, occupancy, reservations, signals, and route search. Convert to a projected surface coordinate explicitly for catchment, labels, or interface positioning.
- Preserve the existing track geometry, train consist mechanics, rail compatibility, YAPF, path signals, and station cargo lifecycle. Extend their rail-specific access paths first. A portal is a validated rail connection with two directions of traversal.
- Keep metro records sparse, and keep local view and tool state out of the simulation. A construction command must carry its target layer or use a command with a single declared layer. Test/query mode must leave authoritative state and random streams untouched. Iterate state in a stable order wherever traversal affects play, serialization, or diagnostic comparisons.
- Treat save/load, owner transfer, station removal, occupied-track edits, and portal changes as part of each subsystem’s design. Cover both the front and rear of a consist when it spans layers. Keep surface APIs stable for existing maps, scripts, and NewGRFs.
- Keep the first playable milestone focused on one underground railway layer, stock track and platform art, surface depots, and ordinary station orders. Review any expansion against the milestone gates.

## Verification

The original cloud checkout has an existing Linux SDL3 Debug build under `build/`. Run from the repository root.

```bash
source /workspace/.openttd-deps/activate.sh
ctest --test-dir build --output-on-failure -j 4
```

The activation script is specific to this cloud environment. For other checkouts, use the dependencies and build steps in [COMPILING.md](COMPILING.md). Record the commit, commands, results, and gaps for each milestone. Use the existing `src/tests/` Catch2 and `regression/` gameplay harnesses for applicable fixtures, and document reproducible scenarios for integration checks.
