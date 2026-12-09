# Metro M2 train movement and routing

Branch `metro/m2-routing`, based on the verified M1 commit `e8ba62deba` in `JeroXFIN/OpenTTD`.

## Implementation

- Native vehicle ticks, depot orders and the send-to-depot command can drive a consist through a metro route. At a junction, train movement can ask YAPF for the first track toward the current order. The layered query handles exact rail locations, existing surface station and waypoint IDs, and surface depots. It reuses the native surface track follower for legacy tunnel, bridge, station and depot traversal.
- The mixed-layer query inherits the native YAPF search queue and uses track length and skipped span length as its costs. Its node key contains projected tile, track direction and layer. A bounded cache stores only adjacent topology, keyed by the full layered identity and existing rail-layout generation. Ownership, rail type, track status and one-way surface entry are evaluated live. The native surface segment cache still handles ordinary surface routes.
- Reversals use the existing train command and movement controller. Nearest-depot search can start from either moving end with its own layer and direction. Depot orders still enter native depot handling and record service.
- Surface orders and road-vehicle crossing collision checks distinguish surface occupants from underground occupants. Underground train parts skip surface visual-effect lookups. The existing train collision path resolves same-layer contact, and the M1 flood and clearance guards protect enclosed trains from unrelated surface events.

[Train movement](src/train_cmd.cpp) · [Layered YAPF](src/pathfinder/yapf/yapf_rail.cpp) · [Surface order processing](src/order_cmd.cpp) · [Crossing collision checks](src/roadveh_cmd.cpp)

## Acceptance fixtures

| Check | Evidence |
| --- | --- |
| Depot dispatch and ten traversals | A stock locomotive and three wagons follow alternating real depot orders through two command-built portals and an underground junction with a dead-end branch. The vehicle tick loop checks each part's layer, projected coordinates, track direction, elevation and spacing. Ten arrivals alternate directions and record service. The fixture checks for unexpected reversals and per-tick position jumps outside depots. |
| Reversal and return | Reverse a four-part consist while straddling the portal and while the front is on the underground curve. Verify that the physical locations swap correctly, then use the normal send-to-depot command to return to the surface. A separate case exercises automatic reversal when the depot is reachable only from the rear. |
| Locations and cache | Compare reachable and unreachable destinations at common surface and underground coordinates. Check distinct packed keys at the maximum supported interior map index at compile time. Warm the cache, demolish the unused connector, verify route loss, rebuild it and compare warm and bypassed-cache results. An existing station with a non-track anchor verifies station ID destination matching. |
| Collisions and crossings | Tick two moving trains with identical XY on different layers. Verify independent movement and compare crossing barring with a surface train present and with only the underground train present. Seed both trains on the same underground track and verify normal crash state from the real tick handler. |
| Surface works and flooding | Build and demolish surface track directly above an enclosed train. A real water tile loop then floods the surface while the train and underground track remain intact. |
| Legacy spans | Compare surface bridge and tunnel runs with the underground layer empty and populated below the span. The train exits at the same position and heading after the same number of movement steps. |

The runtime fixtures use stock vehicles. They use the normal vehicle tick and depot-order paths, with deterministic map and company setup. Collision and flood fixtures place vehicles at controlled starting positions. [Executable acceptance tests](src/tests/metro_integration.cpp)

## Remaining work at the review gate

- M3 owns connected signal propagation, mixed signal and PBS strategies across portals, safe waiting, and contested path reservation and rollback. M2 uses occupancy holds on metro track. Mixed routes in this milestone are exercised with signals absent and forced path reservation disabled.
- The layered route cost currently uses travelled track length and native follower span lengths. The complete native signal, slope and speed penalty model stays with surface YAPF. Tuning mixed-route costs and profiling larger networks remain open.
- M4 and M5 own underground passenger facilities, visual effects, rendering, picking and construction tools. Existing surface station destination matching uses the native station ID.
- M6 owns save format and multiplayer compatibility. The M1 guards against saving an active metro network and constructing metro in multiplayer remain in force.

## Verification

Linux SDL3 Debug in the configured cloud checkout.

```bash
source /workspace/.openttd-deps/activate.sh
cmake --build build --parallel 3
build/openttd_test '[metro]' --reporter compact
ctest --test-dir build --output-on-failure -j 4
```

- Incremental build passed.
- Focused metro suite passed **17/17 tests** with **471,561 assertions**.
- Full CTest suite passed **117/117 tests**, including all 100 original baseline checks and the four gameplay regressions.
