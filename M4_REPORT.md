# Metro M4 underground passenger stations

Branch `metro/m4-stations`, based on the approved M3 commit `2262a4e76f` in `JeroXFIN/OpenTTD`.

## Implementation

- `BuildMetroStation` creates one independent straight platform. It allocates a native station ID and train facility and can convert compatible underground track or build new rail. It leaves surface tiles untouched. `RemoveMetroStation` removes the whole station, optionally retaining the underground railway. Both commands validate ownership, occupancy, reservations and geometry before writing.
- Each platform cell records its station ID. The station object carries projected bounds for its spread, catchment, sign and order estimates. Native surface platform bounds and membership remain separate. The native station destructor invalidates station orders and cleans up cargo, link graphs and nearby lists. Company transfer and liquidation account for underground platform tiles.
- Train routing, station arrival and loading check the actual rail location and station ID. The train uses the native stop-position calculation, overhang rule and loading code. The station uses native cargo acceptance, ratings, waiting lists and payment. It discovers nearby houses and industries through projected catchment. The house construction and removal paths refresh station acceptance and nearby-town membership.
- The layered reservation planner extends the YAPF platform-entry destination to the far end of an underground platform, acquiring each cell in the existing transaction. It checks clearance beyond the last hazard at the actual stop position. Native tail release still releases reservations on each layer.

[Station commands](src/station_cmd.cpp) · [Metro rail cells](src/metro_rail.cpp) · [Catchment](src/station.cpp) · [Train stops](src/train_cmd.cpp) · [Reservation planning](src/pbs.cpp) · [Cargo economy](src/economy.cpp)

## Acceptance coverage

| Fixture | What it checks |
| --- | --- |
| Scheduled passenger service | A stock locomotive and passenger carriage leave a surface depot through a signalled portal and serve two underground stations on normal orders. Stock houses generate waiting passengers at both stations. The fixture checks the native cargo queues, train loading, last-visited IDs, ratings, delivered-cargo counter, and company train-revenue ledger. It then removes a station after the train clears it and checks that the other station and its order remain active. |
| Platform geometry and layer isolation | Separate surface and underground stations share coordinates and have different platform lengths. Trains stop on the ordered layer. A short consist fits the platform, and a longer consist approaches from the opposite side through a portal and reserves a short platform while its tail overhangs it. Demolition respects underground occupancy while allowing an overlapping surface train to continue loading. |
| Catchment and house changes | Both catchment settings cover the projected radius through distance four and exclude distance five. Native house construction adds the nearby station and updates acceptance. Clearing those houses removes coverage and acceptance. A command estimate leaves station count and infrastructure unchanged, and platform removal clears the orders and retains rail when requested. |
| Ownership and whole-station removal | The two platform axes work with stock rail geometry. Building on empty underground cells creates rail, and full demolition removes it. Company transfer moves the station, platform and infrastructure counts, and company liquidation removes them. |

The headless service fixture initializes stock cargo, houses and station data, then runs the native economy timer, landscape tile loop and vehicle ticks. It uses the native loading and payment paths and reads the actual company ledger. [M4 fixtures](src/tests/metro_integration.cpp)

## Remaining scope and M3 debt

- M4 implements one straight underground platform per station. Metro stations use the stock cargo model, with passengers covered by the service fixture. Construction GUI, platform visuals, multiplayer and savegame support remain future milestones. The offline command and metro-save guards remain active.
- Underground platforms are reserved as individual adjacent rail cells. Mixed-layer reservations over compressed legacy tunnel, bridge and surface station spans still fail closed. The planner can wait on the cheapest route while an alternate is clear. Large-network retry and signal walk costs remain unmeasured. [M3 report](M3_REPORT.md)

## Verification

The Linux SDL3 Debug build passed. The final focused run passed **26 metro tests and 485,399 assertions**. The isolated passenger-service run credited **122 base currency units** to the company's train revenue ledger for **40 passenger deliveries** within **16 simulated economy days**.

CTest passed **126 of 126** tests, including all 100 original baseline checks and the four gameplay regressions. The source and acceptance tests are in commits `2ce793c436` and `bac874278c`.

```bash
source /workspace/.openttd-deps/activate.sh
cmake --build build --parallel 4
build/openttd_test '[metro]' --reporter compact
build/openttd_test 'Scheduled underground trains*' --reporter compact --success
ctest --test-dir build --output-on-failure -j 4
```
