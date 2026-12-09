# Metro M1 storage and construction

Branch `metro/m1-construction`, based on `ebf4d04751` in `JeroXFIN/OpenTTD`.

## Implementation

- `BuildMetroTrack(tile, track)`, `RemoveMetroTrack(tile, track)`, `BuildMetroPortal(head, direction)` and `RemoveMetroPortal(head)` are native typed commands. A piece uses the existing rail geometry, so adding compatible pieces forms curves and junctions. The command dispatcher handles estimation and charges the executing company. Costs use the existing rail and tunnel prices, and overlapping track pieces count toward infrastructure using the ordinary railway rule. [Command declarations](src/metro_cmd.h)
- Sparse records are allocated only for actual underground rail. A portal uses an existing same-owner, unsignalled straight surface rail head and one or two dry, clear ramp tiles on flat level-zero or level-one terrain. The ramp drops one height level per tile to the fixed underground datum. The head remains ordinary surface rail. Portal removal removes the whole ramp and both directions of the link, preserving the original surface head.
- The footprint is protected for the portal's lifetime. Clear, rail construction and conversion, terraforming, tree planting, flooding, and intersecting bridge or tunnel construction honor that protection. Terrain directly over ordinary enclosed rail remains independent. Commands reject occupied or reserved infrastructure before writing state. The crash cleanup and flooding paths distinguish underground train parts from surface infrastructure.
- Metro infrastructure participates in company takeover, liquidation and the existing company recount. The existing map allocation hook resets the sparse records when a map is replaced.

## Acceptance fixtures

| Area | Executable coverage |
| --- | --- |
| Surface independence | Build a straight and a curve into a junction under a road, house, railway, and railway station on a 64 × 64 map. Compare every surface tile field after construction and demolition. |
| Command state | Compare estimated build and demolition cost to balance deltas, verify native rail infrastructure counts, and check that insufficient funds, ownership, occupancy, reservations, water and invalid coordinates leave the ledger and topology intact. |
| Portal topology and clearance | Check all four orientations, reciprocal links, level-one two-tile grades, bridge conflicts, a legacy tunnel crossing, footprint protection and release after demolition. The legacy surface tunnel control runs with or without enclosed metro track below it. |
| Sparse storage and boundaries | Build ten cells on 64 × 64 and 4096 × 4096 maps and compare record counts. Replace the map and verify an empty store. Check a rectangular map with both freeform-edge settings and reject zero-coordinate, void and out-of-bounds tiles. |
| Ownership and movement | Run the ordinary company transfer, recount and liquidation paths. Exercise a three-part train crossing and reversing on the command-built topology, including the shortened-wagon fixture and the two-tile ramp. |

## Scope at the review gate

- M2 owns full train routing and servicing on the constructed network, broader mixed-traffic and collision tests, and route-cache behavior.
- M3 owns connected signals, contested path reservations and rollback. M1 guards edits against the current layer's reservations and actual occupancy.
- M4 and M5 own underground stations, construction tools, real sprite visibility and live picking.
- M6 owns metro save format and multiplayer. Construction commands are single-player. Saving with active metro infrastructure returns an explicit error before opening the destination, or before writing to a save filter. This protects the existing save and avoids dropping the experiment's unsaved state silently.

## Verification

Linux SDL3 Debug using the configured cloud build.

```bash
source /workspace/.openttd-deps/activate.sh
cmake --build build --parallel 3
build/openttd_test '[metro]' --reporter compact
ctest --test-dir build --output-on-failure -j 4
```

- Incremental build passed.
- Focused metro suite passed **9/9 tests** with **9,222 assertions**.
- Full CTest suite passed **109/109 tests**, including all 100 original baseline checks and all four original gameplay regressions.

The native command fixture uses the [construction tests](src/tests/metro_construction.cpp). The [integration tests](src/tests/metro_integration.cpp) retain the Phase 2 routing and movement controls on command-built infrastructure.
