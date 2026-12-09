# OpenTTD Metro roadmap

This plan starts from `JeroXFIN/OpenTTD` commit `a7b8908c2ec01407f3b1e114fd6b681935c66c88`. Phase 1 delivers the audit and this plan. The implementation milestones below require review of the architecture and a separate go-ahead. Work stays in this fork.

## First playable release

A player can use the normal rail toolbar and an underground construction view to connect surface rail to one sparse metro layer. Standard rail trains can leave an existing surface depot, pass through straight portal connectors, take curves and junctions, obey path signals, and serve two underground passenger stations under a built-up town. Each station has one straight platform and uses the surface projection of the platform for ordinary catchment. The line and running trains persist across a save and can be built and operated in multiplayer between matching builds of the fork.

Use existing rail and train geometry, stock assets, standard rail (`RAIL`), same-company ownership, and surface depots. Further underground levels, underground depots, freely graded underground track, custom station graphics, and expanded script or NewGRF interfaces are follow-on scope. The first portal design targets low, dry, flat terrain with a bounded straight grade. The proposed metro rail elevation is `-TILE_HEIGHT`. M0 settles the portal footprint, grade and coordinate handling before they become command or save format contracts.

## Sequence and effort

Ranges are engineering days for one developer familiar with OpenTTD. They include the code changes and acceptance work for each milestone. They are planning estimates derived from the baseline call sites. Portal geometry, movement and reservation integration are the main sources of uncertainty. Reestimate after M0 and M3, and before committing to a release date.

| Milestone | Depends on | Estimate | Basis in the baseline |
| --- | --- | ---: | --- |
| M0. Portal and identity feasibility | Phase 1 review | 3–5 | Train inclination, collision, movement, rail following and projection share X/Y and use surface assumptions at different points. |
| M1. Storage and construction | M0 | 7–12 | New sparse records, track and portal command validation, terrain interactions and company accounting. |
| M2. Train movement and routing | M1 | 12–20 | Per-vehicle-part state, `TrainController`, reverse and depot behavior, and rail YAPF keys, destinations and cache invalidation. |
| M3. Reservations and signals | M2 | 9–15 | PBS follow, reserve, rollback and release paths, signal segment traversal and occupancy isolation. |
| M4. Passenger stations | M2, M3 | 10–16 | Station membership and spread, platform stop and occupancy, cargo loading and acceptance, and station lifecycle hooks. |
| M5. Viewport and construction tools | M1–M4 for acceptance | 6–10 | Dedicated projection and picking path, previews, drag and order tools, dirty bounds and train drawing. |
| M6. Persistence, multiplayer and compatibility | M1–M5 for acceptance | 8–14 | Versioned chunks and train state, after-load reconstruction, join-in-progress, command replay and compatibility fixtures. |
| **Total** | | **55–92** | M5 can start after M1 and save and network fixtures can start before M6. The total is effort, so overlap changes elapsed time. |

M2 uses a single train for its route fixture and two trains for a controlled collision fixture. Contested reservations gate M3, and scheduled passenger service gates M4. Design the command arguments and persistent fields in M1 and M2 so later integration tests exercise the same state. Until M6 verifies persistence and network behavior, metro-enabled builds are development builds.

## M0. Prove the rail location and portal seams

Phase 2 implements this proof on the separate `metro/phase-2-poc` branch. The native train fixture and offscreen projection fixture cover the geometry, movement, reservation isolation and legacy tunnel checks. The projection fixture uses a synthetic sprite at train and track coordinates. The report records the remaining acceptance gaps for review before M1. [Phase 2 report](PHASE2_REPORT.md)

In isolated scratch work, trace a train across an explicit reciprocal portal segment with an independent physical tile and rail layer. Determine deterministic Z and incline updates through the proposed grade, including per-wagon transitions. Compare the scoped seam with the existing surface and tunnel/bridge paths. Use the same adjacent-edge query in the experiment for movement and rail following. Record assumptions on supported portal terrain, coordinate validity, clipping and transition clearance. [Train movement](src/train_cmd.cpp) · [Ground vehicle inclination](src/ground_vehicle.hpp) · [Rail track follower](src/pathfinder/follow_track.hpp) · [Tile projection](src/viewport.cpp)

### Acceptance

- On a fixed small map, a locomotive and at least two wagons each traverse the proposed connector in both directions. A position trace records a state with parts on both layers, valid surface X/Y for each part, one layer transition per part per passage and the expected rail Z at every connector boundary. Reverse once in the straddling position and verify that each part follows the reciprocal edge.
- Put usable surface track above an underground cell. Prove that one rail follower step respects the current layer at that X/Y and that the portal is the sole edge between layers. Check all four portal orientations in the edge model, off-map and mismatched endpoints, and one out-of-range grade.
- Run an existing surface train through a legacy tunnel or bridge on the fixture before and after adding the experimental connector. Verify the same exit, direction and arrival tick on the unaffected route.
- Draw and pick one train and one underground cell at the proposed datum in two viewport zoom levels. Ground geometry, shared-coordinate occupancy, tail clearance and rail reachability have explicit ownership in the design notes.
- Record which existing calls can keep a surface-only input, the train and routing calls that must carry layer, the portal representation decision and any remaining signed-Z issue. Keep the experiment outside the deliverable branch. Reassess the connector or layer representation before M1 if the spike requires generic `TileIndex` changes or fails the movement and reachability checks.

## M1. Build sparse topology and construction commands

Introduce a scoped rail-location type, sparse rail cells and reciprocal portal metadata. Add commands for placing and removing standard rail and connectors with correct cost, owner, availability, occupancy and topology validation. Reuse track geometry and the command estimate/execute pattern. Establish reset, ownership transfer and cleanup hooks where the baseline sweeps surface tiles. Exercise commands through the command dispatcher even if the GUI is still pending. [Map access](src/map_func.h) · [Rail construction](src/rail_cmd.cpp) · [Portal reference](src/tunnelbridge_cmd.cpp) · [Terraforming](src/terraform_cmd.cpp) · [Company ownership](src/economy.cpp)

### Acceptance

- On a 64 × 64 fixture, create a straight, a curve and a junction under existing road, houses, railway and a station or bridge. Check affected surface tile fields and owners for exact equality before and after underground placement and removal. Track and portal records appear only for the occupied metro cells or explicit connector footprint.
- For an affordable command, compare the estimate to the actual balance and infrastructure deltas. Estimation changes zero map, company, portal and reservation records. Invalid edges, unsupported terrain or grade, wrong owner, a conflicting surface footprint and a rejected occupied edit leave both stores and the balance unchanged.
- Build the four legal portal orientations and enumerate their reciprocal endpoints. Each connects exactly the intended two layer locations. Removing a legal empty connector removes both endpoint references and every associated reservation of footprint space. An attempted disruptive terraform or surface clear follows the documented rejection rule during the connector's lifetime. A portal with inadequate clearance from an existing tunnel or bridge is refused, and a grade-separated crossing outside the connector footprint leaves the existing route intact.
- On separate 64 × 64 and 4096 × 4096 maps, the same ten occupied metro positions produce the same number of occupied records. An empty map has zero metro records and allocates zero dense underground tiles. Company transfer followed by removal leaves no orphaned tracks, portal links or accounting entries. Starting a new game empties all stores.
- On a 64 × 128 map, test both freeform-edge modes. Reject commands that reach a void tile, a zero-coordinate border, or the opposite side of a row, and verify no wrapped or partially built metro cells.

## M2. Move and route existing trains

Extend the train rail-location seam through movement, direction and stop checks, reversal, per-part railtype and elevation, and YAPF traversal, node keys, cache and destination checks. Include layer-aware occupancy and basic track reservation for the controller's movement and reversal checks. Keep regular tunnel/bridge wormholes active on the surface graph. Preserve depot visits and collision detection for trains on the same track. Use the existing terrain path for surface Z. [Train movement](src/train_cmd.cpp) · [Collision and tile occupancy](src/vehicle.cpp) · [Rail YAPF](src/pathfinder/yapf/yapf_rail.cpp) · [Rail node and cache keys](src/pathfinder/yapf/yapf_node_rail.hpp) · [Rail destinations](src/pathfinder/yapf/yapf_destrail.hpp)

### Acceptance

- One stock locomotive with at least four vehicles in its consist leaves a surface depot and reaches the far surface end of a two-portal route with a curve and a choice of underground junction branches. It takes the connected route to the target in both directions and completes ten traversals with no teleport, unexpected reversal, separation or collision.
- Force a reversal with front and rear parts on different layers, then on an underground curve. Check per-part locations and trackdirs, verify consist order and spacing, and observe a successful return to the surface depot.
- Run paired route queries that start at the same X/Y and trackdir in opposite layers against the same warm cache. They produce their distinct expected paths. Check that valid rail keys near the maximum map index remain distinct from one another and from invalid locations. With no train on a cached connector, remove it and verify loss of reachability, then rebuild it and verify recovery with warm and cold caches. A disconnected surface shortcut is never selected, and a depot-return query finds the linked surface depot.
- Run two trains on independent tracks with the same projected X/Y and verify zero cross-layer collisions and zero false surface crossing activations. Force equivalent same-layer contact in a controlled fixture and verify the normal crash result. While a metro vehicle is below an unrelated surface tile, test an otherwise legal surface edit and a surface flood event. Neither should report or affect the underground vehicle. Run the existing surface bridge and tunnel scenarios with the new layer empty and populated elsewhere.

## M3. Make junctions safe with path signals

The `metro/m3-signalling` branch implements directional underground path-signal commands and mixed-layer reservation ownership. The M3 report records the acceptance results and the remaining limitations on route selection and reservation length. [M3 report](M3_REPORT.md)

Add stock path signal construction and rendering data for metro cells. Route PBS reservation, occupancy and signal propagation through the layer-aware rail location and portal edges. Exercise terminal and portal holding, conflict rollback, tail release, reservation invalidation and reverse or crash handling. Preserve existing surface signal behavior on mixed routes. [PBS](src/pbs.cpp) · [Signal segment traversal](src/signal.cpp) · [Reservation decisions in YAPF](src/pathfinder/yapf/yapf_rail.cpp)

### Acceptance

- With two trains and a shared underground junction, run 100 conflicting route attempts. At each conflict at most one train owns the contested track reservation. Verify that the other train stops at its path signal, that the reservation remains through the last affected vehicle part, and that the waiting train gets a route after clearance. Exercise a one-way path signal and verify no route in the prohibited direction.
- Reserve a path across a portal with a train straddling it. Verify that reservations on the connector and each layer release once the last part clears them. Inject a failure after the first tentative path hold. Compare the failed attempt's reservations, incumbent reservations and affected signal aspects to the pre-attempt state. Reverse a train, and exercise a crash or consist removal, to verify that abandoned or occupied reservations match the resulting state.
- Independently reserve equivalent rail above and below at the same X/Y. Assert separate reserving trains and independent signal states across the same ticks. Put a conventional surface block signal upstream of the portal and verify that occupancy on the connected underground route updates its aspect while occupancy on disconnected projected track leaves it unchanged. Refuse removal of occupied or actively reserved infrastructure with the command state unchanged.

## M4. Make underground passenger stations operational

The `metro/m4-stations` branch adds native station construction and scheduled passenger service across the underground layer. [M4 report](M4_REPORT.md)

Allocate normal station IDs for separate metro stations. Add layer-aware platform membership and train stop checks. Feed the projected platform footprint into station spread and catchment, including updates when houses are built later. Use existing station orders, cargo acceptance, waiting lists, loading, unloading and payment. Wire facility and ownership changes into the normal station lifecycle. [Station commands](src/station_cmd.cpp) · [Station spread and catchment](src/station.cpp) · [Station stop positioning](src/train_cmd.cpp) · [Loading and payment](src/economy.cpp)

### Acceptance

- Run one scheduled passenger train from a surface depot through two underground stations. Within a fixed test run of at most 12 game months, observe passengers waiting at both stations, a positive loaded and unloaded count, and at least one paid passenger delivery. Orders, last station visited and station ratings refer to the intended station IDs.
- Position an independent surface station directly above an underground platform. Run orders targeting each station and pass the shared coordinates on each layer. Verify that a train stops and loads only at the ordered station on its actual layer, and that its platform length comes from continuous compatible tiles there. Exercise a train shorter than the platform, a train longer than the platform and a reverse approach.
- Check projected passenger catchment with sampled producing houses inside the radius, at radius four and at distance five along one tile axis. Run with both modified and unmodified catchment settings and add one house after building the station. Verify expected nearby-station membership and acceptance after construction and removal.
- Remove the underground platform after its train has left. Verify the expected change to train facilities, spread, nearby lists and the affected station orders. Surface station tiles and passenger service above still pass the same fixture.

## M5. Expose the complete construction loop in the UI

Add a dedicated underground view and rail placement tools for track, portal, path signal, platform and demolition. Match the view's projection and picking, pick the underground station for orders from that view, and show build previews and errors on the intended layer. Reuse stock train and track visuals where their existing context is valid. [Viewport and picking](src/viewport.cpp) · [Rail toolbar](src/rail_gui.cpp) · [Order selection](src/order_gui.cpp)

### Acceptance

- In a normal client, start a new map and use the GUI to lay a portal, drag rail, add a curve and junction, place path signals and two passenger platforms, and connect to surface rail and a depot. Open a train's orders and use each underground station to set a stop. Complete the M4 service fixture with the resulting line.
- At minimum, default and maximum supported zoom, pick an underground cell at shared X/Y with a known surface structure while scrolled to two different positions. The preview, click and drag end select the expected metro tile. Repeat in surface view and verify the normal surface selection and no accidental layer edits. Switching views mid-drag cancels or binds the operation to its originating layer deterministically.
- With a consist straddling the portal, each part appears in its intended view. Verify that each view redraws immediately after construction, reservation changes, deletion, train movement, and view toggles. Check that owner, estimated cost, unavailable command and blocked-deletion feedback use the actual construction target.

## M6. Prove save, replay and fork compatibility

Register versioned metro data and train-part state in save/load, reconstruct derived occupancy, routing and station caches, and validate references before resuming simulation. Send actual typed commands through a dedicated server, with a deterministic validation and iteration order. Exercise compatibility with stock game assets and an existing train NewGRF that runs on standard rail. Record the fork save and network version boundary. [Save format and versioning](src/saveload/saveload.h) · [After-load reconstruction](src/saveload/afterload.cpp) · [Vehicle persistence](src/saveload/vehicle_sl.cpp) · [Command synchronization](src/network/network_command.cpp) · [Railtype resolution](src/newgrf_railtype.cpp)

### Acceptance

- Load an unmodified baseline save and verify empty metro state and unchanged operation of its service. In metro fixtures, save at four points (empty metro, train fully underground, consist straddling a portal, and an active reservation or loading stop). Reload each and compare canonical rail records, station membership and cargo, per-part position and layer, and the relevant reservation and signal state. On a platform fixture, confirm the M4 catchment and acceptance expectations are reconstructed after reload, including the house built after the station. Replay the next 1,000 ticks with the same scheduled inputs and compare simulation results with an uninterrupted run.
- Reject test saves with a duplicate sparse key, nonreciprocal portal, missing station or impossible vehicle layer/location using a load error. Reload a healthy baseline save after each failure to check cleanup. Verify that the baseline binary rejects a metro save explicitly and that a baseline network client is rejected before company selection or command execution.
- With a dedicated server and two same-fork clients on a fixed seed, execute at least 100 accepted and rejected construction, demolition and order operations while the line runs for 10,000 ticks. Join a client during a straddling or reserved state, then reconnect and continue the service. Verify zero desyncs and equal canonical metro state, vehicle/station state and command costs at recorded checkpoints. Exercise different local viewport modes on the two clients.
- Complete the playable fixture with stock assets and one identified compatible standard-rail train NewGRF, in both cases including a save and reload. On a metro-empty save, compare surface NewGRF rail and station behavior with the baseline. Record the exact NewGRF version and provenance used for reproducibility.
- Re-run the 100 baseline CTest cases, including the four gameplay regressions, along with every new acceptance check. Repeat map generation, rendering and save smoke tests. Compare the median of seven identical fixed-seed surface-only simulation runs on paired debug builds. Investigate and attribute any sustained slowdown over 5% before release. Report sample configuration and variation with the result.

## Verification in the configured cloud workspace

Run the baseline suite from the repository root with the configured local dependencies.

```bash
source /workspace/.openttd-deps/activate.sh
ctest --test-dir build --output-on-failure -j 4
```

For implementation review, keep a fixed seed or reusable fixture manifest for each scenario. Record the revision and build configuration, input commands, expected results, and failure traces. Before advancing past a milestone, complete its acceptance checks and the applicable baseline regressions. When a portal, movement, reservation or load invariant fails, keep the dependent milestone gated and revise the failing seam or acceptance fixture against the baseline source.
