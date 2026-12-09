# Metro Phase 2 proof of concept

Base `a7b8908c2ec01407f3b1e114fd6b681935c66c88` in `JeroXFIN/OpenTTD`. The Phase 1 documentation commit remains on `metro/development`. The implementation and evidence are on `metro/phase-2-poc`.

## Demonstrated behavior

| Check | Demonstration |
| --- | --- |
| Shared horizontal coordinates | An ordinary surface rail and an underground rail coexist at the same tile index. Layer identifies separate tracks and reservation state. The underground train leaves surface ground and track-clearance queries free above it. |
| Reciprocal portal and grade | The topology test checks all four portal orientations, reciprocal endpoints, a duplicate head and an out-of-bounds step. An executable fixture drives a stock locomotive and two wagons through the portal in both directions. It checks actual rail height, projected tile, occupied-track reservation and a maximum one-unit Z change on every movement step. |
| Consist reversal | The native reversal command is exercised fully underground and mid-ramp, including a mixed-length consist with shortened wagons. The train returns to surface rail, and the last part releases the underground holds. |
| Routing and reservations | Native YAPF search machinery finds the route across the connector in both directions. At identical XY it finds the intended same-layer route and fails the disconnected cross-layer route. Two holds can coexist at the same XY, a duplicate hold fails, and clearing the metro hold preserves the surface hold. |
| Legacy operation | A stock train takes the same 112 movement steps to the same tile and heading through a legacy rail tunnel with metro track absent and with metro track below the tunnel. |
| Projection | The actual viewport sprite blitter draws markers offscreen at two zooms. Picking the underground marker with its rail datum recovers the source XY. This uses synthetic sprites and a test-side inverse projection. |

The movement fixture assembles stock parts with the rail vehicle and consist commands, places the train on normal rail at engine-defined spacing, and calls the native movement controller one step at a time. The exact-location route query is exercised directly. The fixture has a fixed map, a single owner, conventional rail, and no signals or timetable. It gives repeatable evidence about train movement and occupancy. It leaves end-to-end dispatch and normal gameplay lifecycle for later work.

## Architecture review and open risks

- **Identity and YAPF.** A rail location includes the layer, while the dense map and tile index are surface coordinates. The metro query keys its search nodes by tile, direction and layer and deliberately has no shared segment cache. Cached metro order and depot routing, route invalidation under gameplay edits, and peak search cost still need verification.
- **Reservations and signals.** Basic reservations use the native overlap rule. Tail-release and independent reservation bits are covered. Existing surface signal and reservation-owner scans now exclude underground trains. Connected signal blocks, multi-train PBS, reservation ownership across a planned path, and atomic rollback remain open. There is no contested-junction or signal aspect test at this gate.
- **Consist state.** Native flip reversal swaps the layer with the physical tile, track and Z. The stock and shortened-wagon fixtures cover straddling. Further checks should cover backing-up mode, articulated vehicles and real-world NewGRF length changes.
- **Collisions and occupancy.** Surface ground and track clearance are tested directly. Collision candidate filtering uses rail layer and allows interaction along the actual portal edge. The fixture does not run a two-train collision test. Surface flooding, road vehicles, crash cleanup and portal footprint protection need further integration before public construction commands.
- **Experimental boundaries.** Fixture APIs activate metro topology in process. There is no construction UI, production underground draw/pick path, save/load support, network protocol, or passenger station work. The two-zoom test demonstrates the projection seam using markers. Real train sprite visibility and viewport picking remain open. Review this evidence before continuing to M1.

## Changed files

| Area | Files |
| --- | --- |
| Storage, adjacency and map lifecycle | `src/metro_rail.{h,cpp}`, `src/map.cpp`, `src/CMakeLists.txt` |
| Movement, inclination and reversal | `src/train.h`, `src/train_cmd.cpp` |
| Route search | `src/pathfinder/yapf/yapf.h`, `src/pathfinder/yapf/yapf_rail.cpp` |
| Track holds, clearance and signal occupancy | `src/pbs.{h,cpp}`, `src/signal.cpp`, `src/vehicle.cpp` |
| Tests | `src/tests/metro_integration.cpp`, `src/tests/metro_projection.cpp`, `src/tests/CMakeLists.txt` |

## Verification

Linux SDL3 Debug in the configured cloud checkout.

```bash
source /workspace/.openttd-deps/activate.sh
cmake --build build --parallel 2
build/openttd_test '[metro]' --reporter compact
ctest --test-dir build --output-on-failure -j 4
```

The focused run passed four test cases with 5,824 assertions.

The full CTest run passed **104/104**, including all 100 baseline checks and the four gameplay regressions.
