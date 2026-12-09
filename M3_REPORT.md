# Metro M3 reservations and signals

Branch `metro/m3-signalling`, based on the verified M2 commit `3a39fb495c` in `JeroXFIN/OpenTTD`.

## Implementation

- Native `BuildMetroSignal` and `RemoveMetroSignal` commands manage directional path signals, including one-way entry. Signal presence, aspect and direction live in the sparse underground cell. Commands reuse native pricing, construction validation and company signal counts. The routing follower filters prohibited directions.
- A mixed-layer route uses the existing YAPF search. At a facing path signal, a train acquires the required track bits with the native overlap rules. The planner looks for enough room after the last junction, crossing or connector to wait safely, or a surface depot. It publishes reservation owners, green aspects and any surface crossing barrier changes after every hold succeeds. A failed attempt releases just the holds acquired in that attempt.
- Movement follows the train's owned track and stops before a conflicting path signal. Reservations under the consist stay held through tail passage. Reversal and crash abandon unused holds, and explicit vehicle removal and depot arrival clear the remaining owned path.
- The native signal block walk uses a layer-aware location. It crosses reciprocal portal edges and considers underground occupancy in the connected block. Surface signals over unrelated underground track keep their own occupancy and reservation state. Native surface tunnel and bridge traversal remains in the surface signal walker.
- Edits that would remove occupied or actively reserved metro rail are refused. Surface edits also protect track held by the layered reservation planner. The save and multiplayer construction guards remain unchanged.

[Layered path reservations](src/pbs.cpp) · [Signals and topology](src/metro_rail.cpp) · [Native block traversal](src/signal.cpp) · [Vehicle movement and tail release](src/train_cmd.cpp)

## Acceptance fixtures

| Case | Coverage |
| --- | --- |
| Contested junction and rollback | Two trains approach a merging underground junction from opposite branches. The fixture injects a conflict by holding the incumbent at the junction, downstream of two free approach tracks. Over 100 attempts, the contender releases both tentative holds on failure while the incumbent's reservation and the signal aspects retain their previous state. The test checks exclusive junction ownership as normal ticks stop the waiting train at red and let it proceed after clearance. |
| One-way gate | A wrong-way YAPF query fails, and normal ticks stop a train at the prohibited entrance. Removing the signal restores reachability. |
| Portal and tail | A surface path signal reserves through the connector. A stock consist straddles the portal. The test checks ownership while parts occupy each connector tile, release after the tail crosses, and cleanup on depot arrival. |
| Cleanup | The native reverse command, crash path and consist destruction release the abandoned junction. The wreck holds the occupied rail until removal, and the entry signal returns to red. |
| Separation and propagation | Separate upper and lower trains hold independent reservations at the same projected coordinates. A detached underground train moves directly below a conventional surface signal without changing it. Occupancy on the connected underground route turns that signal red while an unrelated overlapping signal stays green. Removing the connected train clears the surface signal. |
| Safe demolition and baseline | Removing an actively held junction returns an error and preserves funds and reservations. Earlier metro tests cover occupied track and portals, routing, crossings, construction and flooding, and unchanged surface tunnel and bridge runs. |

[Executable fixtures](src/tests/metro_integration.cpp)

## Remaining risks and scope

- A layered reservation plans consecutive track locations. It fails closed when a single reservation would have to cross a compressed legacy span or station platform. Ordinary surface-only span and platform handling remains in the native path. Expansion of layered holds over compressed segments needs separate verification.
- Mixed-route scoring retains the M2 length and span costs. The route search does not try a more expensive alternate when the chosen route is temporarily held. Closely spaced signals can also force a conservative wait if the resulting path supplies too little room for the complete consist. Unordered searches use a depot, line end or preceding edge of another facing signal as a stopping goal. Large yards, repeated route searches at red signals, and native signal-block capacity limits need profiling and stress testing. The signal block walk runs when the front or tail changes underground tiles. The sparse owner registry scans its live holds when abandoning a route.
- Metro signal presence and aspects are available for later rendering. Construction GUI, underground passenger stations, live viewport visuals, savegame serialization and multiplayer remain outside M3.

## Verification

Linux SDL3 Debug in the configured cloud checkout, using implementation commit `a06f87f688`. The incremental build succeeded. The focused suite passed all 22 metro tests with 483,662 assertions. CTest passed all 122 tests, including the 100 original baseline checks and all four gameplay regressions (`regression_regression`, `regression_stationlist`, `regression_gs` and `regression_gs_compat`).

```bash
source /workspace/.openttd-deps/activate.sh
cmake --build build --parallel 3
build/openttd_test '[metro]' --reporter compact
ctest --test-dir build --output-on-failure -j 4
```
