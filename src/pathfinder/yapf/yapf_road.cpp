/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file yapf_road.cpp The road pathfinding. */

#include "../../stdafx.h"
#include "yapf.hpp"
#include "yapf_node_road.hpp"
#include "../../roadstop_base.h"
#include "../../metro_road_internal.h"
#include "../../station_base.h"

#include "../../safeguards.h"


template <class Types>
class CYapfCostRoadT {
public:
	typedef typename Types::Tpf Tpf; ///< pathfinder (derived from THIS class)
	typedef typename Types::TrackFollower TrackFollower; ///< track follower helper
	typedef typename Types::NodeList::Item Node; ///< this will be our node type
	typedef typename Node::Key Key; ///< key to hash tables

protected:
	int max_cost;

	CYapfCostRoadT() : max_cost(0) {};

	/** @copydoc CYapfBaseT::Yapf */
	Tpf &Yapf()
	{
		return *static_cast<Tpf *>(this);
	}

	int SlopeCost(TileIndex tile, TileIndex next_tile, Trackdir)
	{
		/* height of the center of the current tile */
		int x1 = TileX(tile) * TILE_SIZE;
		int y1 = TileY(tile) * TILE_SIZE;
		int z1 = GetSlopePixelZ(x1 + TILE_SIZE / 2, y1 + TILE_SIZE / 2, true);

		/* height of the center of the next tile */
		int x2 = TileX(next_tile) * TILE_SIZE;
		int y2 = TileY(next_tile) * TILE_SIZE;
		int z2 = GetSlopePixelZ(x2 + TILE_SIZE / 2, y2 + TILE_SIZE / 2, true);

		if (z2 - z1 > 1) {
			/* Slope up */
			return Yapf().PfGetSettings().road_slope_penalty;
		}
		return 0;
	}

	/**
	 * Return one tile cost.
	 * @param tile The tile to consider.
	 * @param trackdir The direction of travel.
	 * @return The cost.
	 */
	inline int OneTileCost(TileIndex tile, Trackdir trackdir)
	{
		int cost = 0;
		/* set base cost */
		if (IsDiagonalTrackdir(trackdir)) {
			cost += YAPF_TILE_LENGTH;
			switch (GetTileType(tile)) {
				case TileType::Road:
					/* Increase the cost for level crossings */
					if (IsLevelCrossing(tile)) {
						cost += Yapf().PfGetSettings().road_crossing_penalty;
					}
					break;

				case TileType::Station: {
					if (IsRoadWaypoint(tile)) break;

					const RoadStop *rs = RoadStop::GetByTile(tile, GetRoadStopType(tile));
					if (IsDriveThroughStopTile(tile)) {
						/* Increase the cost for drive-through road stops */
						cost += Yapf().PfGetSettings().road_stop_penalty;
						DiagDirection dir = TrackdirToExitdir(trackdir);
						if (!RoadStop::IsDriveThroughRoadStopContinuation(tile, tile - TileOffsByDiagDir(dir))) {
							/* When we're the first road stop in a 'queue' of them we increase
							 * cost based on the fill percentage of the whole queue. */
							const RoadStop::Entry &entry = rs->GetEntry(dir);
							cost += entry.GetOccupied() * Yapf().PfGetSettings().road_stop_occupied_penalty / entry.GetLength();
						}
					} else {
						/* Increase cost for filled road stops */
						cost += Yapf().PfGetSettings().road_stop_bay_occupied_penalty * (!rs->IsFreeBay(0) + !rs->IsFreeBay(1)) / 2;
					}
					break;
				}

				default:
					break;
			}
		} else {
			/* non-diagonal trackdir */
			cost = YAPF_TILE_CORNER_LENGTH + Yapf().PfGetSettings().road_curve_penalty;
		}
		return cost;
	}

public:
	inline void SetMaxCost(int max_cost)
	{
		this->max_cost = max_cost;
	}

	/** @copydoc CYapfBaseT::PfCalcCostFunc */
	inline bool PfCalcCost(Node &n, [[maybe_unused]] const TrackFollower *follower)
	{
		int segment_cost = 0;
		uint tiles = 0;
		/* start at n.key.tile / n.key.td and walk to the end of segment */
		TileIndex tile = n.key.tile;
		Trackdir trackdir = n.key.td;
		int parent_cost = (n.parent != nullptr) ? n.parent->cost : 0;

		for (;;) {
			/* base tile cost depending on distance between edges */
			segment_cost += Yapf().OneTileCost(tile, trackdir);

			const RoadVehicle *v = Yapf().GetVehicle();
			/* we have reached the vehicle's destination - segment should end here to avoid target skipping */
			if (Yapf().PfDetectDestinationTile(tile, trackdir)) break;

			/* Finish if we already exceeded the maximum path cost (i.e. when
			 * searching for the nearest depot). */
			if (this->max_cost > 0 && (parent_cost + segment_cost) > this->max_cost) {
				return false;
			}

			/* stop if we have just entered the depot */
			if (IsRoadDepotTile(tile) && trackdir == DiagDirToDiagTrackdir(ReverseDiagDir(GetRoadDepotDirection(tile)))) {
				/* next time we will reverse and leave the depot */
				break;
			}

			/* if there are no reachable trackdirs on new tile, we have end of road */
			TrackFollower follower_local{Yapf().GetVehicle()};
			if (!follower_local.Follow(tile, trackdir)) break;

			/* if there are more trackdirs available & reachable, we are at the end of segment */
			if (follower_local.new_td_bits.Count() > 1) break;

			Trackdir new_td = follower_local.new_td_bits.GetNthSetBit(0).value();

			/* stop if RV is on simple loop with no junctions */
			if (follower_local.new_tile == n.key.tile && new_td == n.key.td) return false;

			/* if we skipped some tunnel tiles, add their cost */
			segment_cost += follower_local.tiles_skipped * YAPF_TILE_LENGTH;
			tiles += follower_local.tiles_skipped + 1;

			/* add hilly terrain penalty */
			segment_cost += Yapf().SlopeCost(tile, follower_local.new_tile, trackdir);

			/* add min/max speed penalties */
			int min_speed = 0;
			int max_veh_speed = std::min<int>(v->GetDisplayMaxSpeed(), v->current_order.GetMaxSpeed() * 2);
			int max_speed = follower_local.GetSpeedLimit(&min_speed);
			if (max_speed < max_veh_speed) segment_cost += YAPF_TILE_LENGTH * (max_veh_speed - max_speed) * (4 + follower_local.tiles_skipped) / max_veh_speed;
			if (min_speed > max_veh_speed) segment_cost += YAPF_TILE_LENGTH * (min_speed - max_veh_speed);

			/* move to the next tile */
			tile = follower_local.new_tile;
			trackdir = new_td;
			if (tiles > MAX_MAP_SIZE) break;
		}

		/* save end of segment back to the node */
		n.segment_last_tile = tile;
		n.segment_last_td = trackdir;

		/* save also tile cost */
		n.cost = parent_cost + segment_cost;
		return true;
	}
};


template <class Types>
class CYapfDestinationAnyDepotRoadT {
public:
	typedef typename Types::Tpf Tpf; ///< the pathfinder class (derived from THIS class)
	typedef typename Types::TrackFollower TrackFollower;
	typedef typename Types::NodeList::Item Node; ///< this will be our node type
	typedef typename Node::Key Key; ///< key to hash tables

	/** @copydoc CYapfBaseT::Yapf */
	Tpf &Yapf()
	{
		return *static_cast<Tpf *>(this);
	}

	/** @copydoc CYapfBaseT::PfDetectDestinationFunc */
	inline bool PfDetectDestination(Node &n)
	{
		return IsRoadDepotTile(n.segment_last_tile);
	}

	/** @copydoc CYapfBaseT::PfDetectDestinationTileFunc */
	inline bool PfDetectDestinationTile(TileIndex tile, [[maybe_unused]] Trackdir td)
	{
		return IsRoadDepotTile(tile);
	}

	/** @copydoc CYapfBaseT::PfCalcEstimateFunc */
	inline bool PfCalcEstimate(Node &n)
	{
		n.estimate = n.cost;
		return true;
	}
};


template <class Types>
class CYapfDestinationTileRoadT {
public:
	typedef typename Types::Tpf Tpf; ///< the pathfinder class (derived from THIS class)
	typedef typename Types::TrackFollower TrackFollower;
	typedef typename Types::NodeList::Item Node; ///< this will be our node type
	typedef typename Node::Key Key; ///< key to hash tables

protected:
	TileIndex dest_tile;
	TrackdirBits dest_trackdirs;
	StationID dest_station;
	StationType station_type;
	bool non_artic;

public:
	void SetDestination(const RoadVehicle *v)
	{
		if (v->current_order.IsType(OT_GOTO_STATION)) {
			this->dest_station = v->current_order.GetDestination().ToStationID();
			this->station_type = v->IsBus() ? StationType::Bus : StationType::Truck;
			this->dest_tile = CalcClosestStationTile(this->dest_station, v->tile, this->station_type);
			this->non_artic = !v->HasArticulatedPart();
			this->dest_trackdirs = INVALID_TRACKDIR_BIT;
		} else if (v->current_order.IsType(OT_GOTO_WAYPOINT)) {
			this->dest_station = v->current_order.GetDestination().ToStationID();
			this->station_type = StationType::RoadWaypoint;
			this->dest_tile = CalcClosestStationTile(this->dest_station, v->tile, this->station_type);
			this->non_artic = !v->HasArticulatedPart();
			this->dest_trackdirs = INVALID_TRACKDIR_BIT;
		} else {
			this->dest_station = StationID::Invalid();
			this->dest_tile = v->dest_tile == INVALID_TILE ? TileIndex{} : v->dest_tile;
			this->dest_trackdirs = GetTileTrackStatus(this->dest_tile, TransportType::Road, GetRoadTramType(v->roadtype)).trackdirs;
		}
	}

	const Station *GetDestinationStation() const
	{
		return this->dest_station != StationID::Invalid() ? Station::GetIfValid(this->dest_station) : nullptr;
	}

protected:
	/** @copydoc CYapfBaseT::Yapf */
	Tpf &Yapf()
	{
		return *static_cast<Tpf *>(this);
	}

public:
	/** @copydoc CYapfBaseT::PfDetectDestinationFunc */
	inline bool PfDetectDestination(Node &n)
	{
		return this->PfDetectDestinationTile(n.segment_last_tile, n.segment_last_td);
	}

	/** @copydoc CYapfBaseT::PfDetectDestinationTileFunc */
	inline bool PfDetectDestinationTile(TileIndex tile, Trackdir td)
	{
		if (this->dest_station != StationID::Invalid()) {
			return IsTileType(tile, TileType::Station) &&
				GetStationIndex(tile) == this->dest_station &&
				(this->station_type == GetStationType(tile)) &&
				(this->non_artic || IsDriveThroughStopTile(tile));
		}

		return tile == this->dest_tile && this->dest_trackdirs.Test(td);
	}

	/** @copydoc CYapfBaseT::PfCalcEstimateFunc */
	inline bool PfCalcEstimate(Node &n)
	{
		if (this->PfDetectDestination(n)) {
			n.estimate = n.cost;
			return true;
		}

		n.estimate = n.cost + OctileDistanceCost(n.segment_last_tile, n.segment_last_td, this->dest_tile);
		assert(n.estimate >= n.parent->estimate);
		return true;
	}
};



template <class Types>
class CYapfFollowRoadT {
public:
	typedef typename Types::Tpf Tpf; ///< the pathfinder class (derived from THIS class)
	typedef typename Types::TrackFollower TrackFollower;
	typedef typename Types::NodeList::Item Node; ///< this will be our node type
	typedef typename Node::Key Key; ///< key to hash tables

protected:
	/** @copydoc CYapfBaseT::Yapf */
	inline Tpf &Yapf()
	{
		return *static_cast<Tpf *>(this);
	}

public:

	/** @copydoc CYapfBaseT::PfFollowNodeFunc */
	inline void PfFollowNode(Node &old_node)
	{
		TrackFollower follower{Yapf().GetVehicle()};
		if (follower.Follow(old_node.segment_last_tile, old_node.segment_last_td)) {
			Yapf().AddMultipleNodes(&old_node, follower);
		}
	}

	/** @copydoc CYapfBaseT::TransportTypeCharFunc */
	inline char TransportTypeChar() const
	{
		return 'r';
	}

	static Trackdir stChooseRoadTrack(const RoadVehicle *v, TileIndex tile, DiagDirection enterdir, bool &path_found, RoadVehPathCache &path_cache)
	{
		Tpf pf;
		return pf.ChooseRoadTrack(v, tile, enterdir, path_found, path_cache);
	}

	inline Trackdir ChooseRoadTrack(const RoadVehicle *v, TileIndex tile, DiagDirection enterdir, bool &path_found, RoadVehPathCache &path_cache)
	{
		/* Handle special case - when next tile is destination tile.
		 * However, when going to a station the (initial) destination
		 * tile might not be a station, but a junction, in which case
		 * this method forces the vehicle to jump in circles. */
		if (tile == v->dest_tile && !v->current_order.IsType(OT_GOTO_STATION)) {
			/* choose diagonal trackdir reachable from enterdir */
			return DiagDirToDiagTrackdir(enterdir);
		}
		/* our source tile will be the next vehicle tile (should be the given one) */
		TileIndex src_tile = tile;
		/* get available trackdirs on the start tile */
		TrackdirBits src_trackdirs = GetTrackdirBitsForRoad(tile, GetRoadTramType(v->roadtype));
		/* select reachable trackdirs only */
		src_trackdirs &= DiagdirReachesTrackdirs(enterdir);

		/* set origin and destination nodes */
		Yapf().SetOrigin(src_tile, src_trackdirs);
		Yapf().SetDestination(v);

		/* find the best path */
		path_found = Yapf().FindPath(v);

		/* if path not found - return Trackdir::Invalid */
		Trackdir next_trackdir = Trackdir::Invalid;
		Node *node = Yapf().GetBestNode();
		if (node != nullptr) {
			uint steps = 0;
			for (Node *n = node; n->parent != nullptr; n = n->parent) steps++;

			/* path was found or at least suggested
			 * walk through the path back to its origin */
			while (node->parent != nullptr) {
				steps--;
				if (node->GetIsChoice() && steps < YAPF_ROADVEH_PATH_CACHE_SEGMENTS) {
					path_cache.emplace_back(node->GetTrackdir(), node->GetTile());
				}
				node = node->parent;
			}
			/* return trackdir from the best origin node (one of start nodes) */
			Node &best_next_node = *node;
			assert(best_next_node.GetTile() == tile);
			next_trackdir = best_next_node.GetTrackdir();

			/* Check if target is a station, and cached path leads to within YAPF_ROADVEH_PATH_CACHE_DESTINATION_LIMIT
			 * tiles of the dest tile */
			const Station *st = Yapf().GetDestinationStation();
			if (st) {
				const RoadStop *stop = st->GetPrimaryRoadStop(v);
				if (stop != nullptr && (IsDriveThroughStopTile(stop->xy) || stop->GetNextRoadStop(v) != nullptr)) {
					/* Destination station has at least 2 usable road stops, or first is a drive-through stop,
					 * trim end of path cache within a number of tiles of road stop tile area */
					TileArea non_cached_area = v->IsBus() ? st->bus_station : st->truck_station;
					non_cached_area.Expand(YAPF_ROADVEH_PATH_CACHE_DESTINATION_LIMIT);

					/* Find the first tile not contained by the non-cacheable area, and remove from the cache. */
					auto it = std::find_if(std::begin(path_cache), std::end(path_cache), [&non_cached_area](const auto &pc) { return !non_cached_area.Contains(pc.tile); });
					path_cache.erase(std::begin(path_cache), it);
				}
			}
		}
		return next_trackdir;
	}

	static FindDepotData stFindNearestDepot(const RoadVehicle *v, TileIndex tile, Trackdir td, int max_distance)
	{
		Tpf pf;
		return pf.FindNearestDepot(v, tile, td, max_distance);
	}

	/**
	 * Find the best depot for a road vehicle.
	 * @param v Vehicle
	 * @param tile Tile of the vehicle.
	 * @param td Trackdir of the vehicle.
	 * @param max_distance max length (penalty) for paths.
	 * @return Information about the result of the search.
	 */
	inline FindDepotData FindNearestDepot(const RoadVehicle *v, TileIndex tile, Trackdir td, int max_distance)
	{
		/* Set origin. */
		Yapf().SetOrigin(tile, TrackdirToTrackdirBits(td));
		Yapf().SetMaxCost(max_distance);

		/* Find the best path and return if no depot is found. */
		if (!Yapf().FindPath(v)) return FindDepotData();

		/* Return the cost of the best path and its depot. */
		Node *n = Yapf().GetBestNode();
		return FindDepotData(n->segment_last_tile, n->cost);
	}
};

template <class Tpf_, template <class Types> class Tdestination>
struct CYapfRoad_TypesT {
	typedef CYapfRoad_TypesT<Tpf_, Tdestination>  Types;

	typedef Tpf_                              Tpf;
	typedef CFollowTrackRoad                  TrackFollower;
	typedef CRoadNodeList                     NodeList;
	typedef RoadVehicle                       VehicleType;
	typedef CYapfBaseT<Types>                 PfBase;
	typedef CYapfFollowRoadT<Types>           PfFollow;
	typedef CYapfOriginTileT<Types>           PfOrigin;
	typedef Tdestination<Types>               PfDestination;
	typedef CYapfSegmentCostCacheNoneT<Types> PfCache;
	typedef CYapfCostRoadT<Types>             PfCost;
};

struct CYapfRoad : CYapfT<CYapfRoad_TypesT<CYapfRoad, CYapfDestinationTileRoadT>> {};

struct CYapfRoadAnyDepot : CYapfT<CYapfRoad_TypesT<CYapfRoadAnyDepot, CYapfDestinationAnyDepotRoadT>> {};

Trackdir YapfRoadVehicleChooseTrack(const RoadVehicle *v, TileIndex tile, DiagDirection enterdir, TrackdirBits trackdirs, bool &path_found, RoadVehPathCache &path_cache)
{
	Trackdir td_ret = CYapfRoad::stChooseRoadTrack(v, tile, enterdir, path_found, path_cache);

	return (td_ret != Trackdir::Invalid) ? td_ret : trackdirs.GetNthSetBit(0).value();
}

namespace {

/** Hash a tile, trackdir and layer into one key; the layer keeps the two levels of a tile apart. */
uint32_t LayeredRoadKey(RailLocation location, Trackdir trackdir)
{
	static_assert(2 * MAX_MAP_SIZE_BITS + 5 <= 32);
	return (location.tile.base() << 5) | (to_underlying(trackdir) << 1) | to_underlying(location.layer);
}

struct MetroRoadNodeKey : CYapfNodeKeyTrackDir {
	RailLayer layer;

	uint32_t CalcHash() const { return LayeredRoadKey({this->tile, this->layer}, this->td); }

	bool operator==(const MetroRoadNodeKey &other) const
	{
		return CYapfNodeKeyTrackDir::operator==(other) && this->layer == other.layer;
	}

	void Dump(DumpTarget &dmp) const
	{
		CYapfNodeKeyTrackDir::Dump(dmp);
		dmp.WriteValue("layer", this->layer == RailLayer::Surface ? "surface" : "underground");
	}
};

struct MetroRoadNode : CYapfNodeT<MetroRoadNodeKey, MetroRoadNode> {
	void Set(MetroRoadNode *parent, RailLocation location, Trackdir trackdir, bool choice)
	{
		CYapfNodeT::Set(parent, location.tile, trackdir, choice);
		this->key.layer = location.layer;
	}

	RailLocation GetLocation() const { return {this->GetTile(), this->key.layer}; }
};

/** Follows road from one tile and layer to the next, through portals; the surface is left to the native follower. */
struct MetroRoadFollower {
	RailLocation new_tile;
	TrackdirBits new_td_bits{};
	int tiles_skipped = 0;
	bool reversed = false;

	bool Follow(const RoadVehicle *v, RailLocation old_tile, Trackdir trackdir)
	{
		const DiagDirection exit = TrackdirToExitdir(trackdir);
		const RoadTramType rtt = GetRoadTramType(v->roadtype);
		this->reversed = false;
		this->tiles_skipped = 0;

		if (old_tile.layer == RailLayer::Surface) {
			const MetroPortal *portal = GetMetroRoadPortalAt(old_tile.tile);
			if (portal == nullptr || exit != portal->towards_metro) {
				CFollowTrackRoad follower(v);
				if (!follower.Follow(old_tile.tile, trackdir)) return false;
				this->new_tile = {follower.new_tile, RailLayer::Surface};
				this->new_td_bits = follower.new_td_bits;
				this->tiles_skipped = follower.tiles_skipped;
				this->reversed = follower.new_tile == old_tile.tile;
				return this->new_td_bits.Any();
			}
		}

		this->new_tile = MetroRoadStep(old_tile, exit);
		this->new_td_bits = {};
		if (this->new_tile.tile != INVALID_TILE) {
			if (this->new_tile.layer == RailLayer::Underground) {
				RoadType type = GetMetroRoadType(this->new_tile, rtt);
				if (type != INVALID_ROADTYPE && v->compatible_roadtypes.Test(type)) {
					this->new_td_bits = GetMetroRoadTrackdirs(this->new_tile.tile, rtt, ReverseDiagDir(exit)) & DiagdirReachesTrackdirs(exit);
				}
			} else if (HasTileAnyRoadType(this->new_tile.tile, v->compatible_roadtypes)) {
				this->new_td_bits = GetTileTrackStatus(this->new_tile.tile, TransportType::Road, rtt).trackdirs & DiagdirReachesTrackdirs(exit);
			}
		}
		if (this->new_td_bits.Any()) return true;

		/* A dead end underground: road vehicles turn around, trams only at the end of their track. */
		if (old_tile.layer != RailLayer::Underground) return false;
		if (rtt == RoadTramType::Tram && GetMetroRoadBits(old_tile, rtt).Count() != 1) return false;
		this->new_tile = old_tile;
		this->new_td_bits = GetMetroRoadTrackdirs(old_tile.tile, rtt) & DiagdirReachesTrackdirs(ReverseDiagDir(exit));
		this->reversed = true;
		return this->new_td_bits.Any();
	}
};

struct CYapfMetroRoad;

struct MetroRoadYapfTypes {
	using Tpf = CYapfMetroRoad;
	using TrackFollower = MetroRoadFollower;
	using NodeList = ::NodeList<MetroRoadNode, 8, 10>;
	using VehicleType = RoadVehicle;
};

/** A route search over both road layers, to an order's destination or to any of the vehicle owner's depots. */
struct CYapfMetroRoad : CYapfBaseT<MetroRoadYapfTypes>, CYapfSegmentCostCacheNoneT<MetroRoadYapfTypes> {
	const RoadVehicle *v;
	TileIndex dest_tile = INVALID_TILE;
	StationID dest_station = StationID::Invalid();
	StationType station_type = StationType::Bus;
	bool any_depot = false;
	int max_cost = 0;

	explicit CYapfMetroRoad(const RoadVehicle *v, bool any_depot, int max_cost) : v(v), any_depot(any_depot), max_cost(max_cost)
	{
		if (any_depot) return;
		if (v->current_order.IsType(OT_GOTO_STATION) || v->current_order.IsType(OT_GOTO_WAYPOINT)) {
			this->dest_station = v->current_order.GetDestination().ToStationID();
			this->station_type = v->current_order.IsType(OT_GOTO_WAYPOINT) ? StationType::RoadWaypoint : v->IsBus() ? StationType::Bus : StationType::Truck;
			this->dest_tile = CalcClosestStationTile(this->dest_station, v->tile, this->station_type);
		} else {
			this->dest_tile = v->dest_tile;
		}
	}

	void PfFollowNode(MetroRoadNode &node)
	{
		MetroRoadFollower follower;
		if (follower.Follow(this->v, node.GetLocation(), node.GetTrackdir())) this->AddMultipleNodes(&node, follower);
	}

	bool PfCalcCost(MetroRoadNode &node, const MetroRoadFollower *follower)
	{
		int length = IsDiagonalTrackdir(node.GetTrackdir()) ? YAPF_TILE_LENGTH : YAPF_TILE_CORNER_LENGTH;
		if (follower->reversed) length += YAPF_TILE_LENGTH;
		if (node.key.layer == RailLayer::Surface && IsTileType(node.GetTile(), TileType::Station)) length += YAPF_TILE_LENGTH / 2;
		node.cost = node.parent->cost + length + follower->tiles_skipped * YAPF_TILE_LENGTH;
		return this->max_cost == 0 || node.cost <= this->max_cost;
	}

	bool PfCalcEstimate(MetroRoadNode &node)
	{
		/* Every step moves at most one tile, the cheapest step being a corner, and portals join neighbouring tiles. */
		node.estimate = node.cost;
		if (IsValidTile(this->dest_tile)) node.estimate += DistanceManhattan(node.GetTile(), this->dest_tile) * YAPF_TILE_CORNER_LENGTH;
		return true;
	}

	bool PfDetectDestination(const MetroRoadNode &node) const
	{
		const RailLocation location = node.GetLocation();
		if (this->any_depot) {
			return location.layer == RailLayer::Surface && IsRoadDepotTile(location.tile) && GetTileOwner(location.tile) == this->v->owner;
		}
		if (this->dest_station != StationID::Invalid()) {
			if (location.layer == RailLayer::Underground) {
				return GetMetroRoadStopAt(location.tile) == this->dest_station &&
						GetMetroRoadStopType(location.tile) == (this->station_type == StationType::Bus ? RoadStopType::Bus : RoadStopType::Truck);
			}
			return IsTileType(location.tile, TileType::Station) && GetStationIndex(location.tile) == this->dest_station &&
					GetStationType(location.tile) == this->station_type && (!this->v->HasArticulatedPart() || IsDriveThroughStopTile(location.tile));
		}
		return location.layer == RailLayer::Surface && location.tile == this->dest_tile;
	}

	char TransportTypeChar() const { return 'r'; }
};

struct LayeredRoadRoute {
	const MetroRoadNode *first = nullptr; ///< The startup node the route begins with.
	const MetroRoadNode *last = nullptr; ///< The node at the end of the route.
	bool uses_metro = false;
	bool found = false;
};

LayeredRoadRoute FindLayeredRoadRoute(CYapfMetroRoad &pathfinder, RailLocation origin, TrackdirBits trackdirs)
{
	for (Trackdir td : trackdirs) {
		MetroRoadNode &start = pathfinder.CreateNewNode();
		start.Set(nullptr, origin, td, false);
		pathfinder.AddStartupNode(start);
	}
	LayeredRoadRoute route;
	route.found = pathfinder.FindPath(nullptr);
	const MetroRoadNode *node = pathfinder.GetBestNode();
	if (node == nullptr) return route;
	route.last = node;
	route.uses_metro = origin.layer == RailLayer::Underground;
	for (; node->parent != nullptr; node = node->parent) route.uses_metro |= node->key.layer == RailLayer::Underground;
	route.first = node;
	return route;
}

} // namespace

/**
 * Whether a vehicle on the surface could gain anything from the underground road layer on its way:
 * its destination is an underground stop, or a portal it can use lies roughly between it and its destination.
 * This keeps the layered search away from the many trips that never go near a portal.
 */
static bool MayRouteUnderground(const RoadVehicle *v, const CYapfMetroRoad &pathfinder, TileIndex from)
{
	if (pathfinder.dest_station != StationID::Invalid()) {
		const Station *st = Station::GetIfValid(pathfinder.dest_station);
		if (st != nullptr && !st->metro_road_stop.IsEmpty()) return true;
	}
	if (!IsValidTile(pathfinder.dest_tile)) return false;

	/* A detour through the tunnel can lead a little away from the straight line, so allow some margin. */
	const uint distance = DistanceManhattan(from, pathfinder.dest_tile);
	const int margin = static_cast<int>(std::min<uint>(16 + distance / 4, 64));
	const int min_x = std::min(TileX(from), TileX(pathfinder.dest_tile)) - margin;
	const int max_x = std::max(TileX(from), TileX(pathfinder.dest_tile)) + margin;
	const int min_y = std::min(TileY(from), TileY(pathfinder.dest_tile)) - margin;
	const int max_y = std::max(TileY(from), TileY(pathfinder.dest_tile)) + margin;
	const RoadTramType rtt = GetRoadTramType(v->roadtype);
	for (const auto &[surface, portal] : _metro_road_portals) {
		const int x = TileX(surface);
		const int y = TileY(surface);
		if (x < min_x || x > max_x || y < min_y || y > max_y) continue;
		RoadType type = GetMetroRoadType({portal.underground, RailLayer::Underground}, rtt);
		if (type != INVALID_ROADTYPE && v->compatible_roadtypes.Test(type)) return true;
	}
	return false;
}

bool YapfRoadVehicleChooseLayeredTrack(const RoadVehicle *v, RailLocation location, TrackdirBits trackdirs, Trackdir &choice, bool &path_found)
{
	CYapfMetroRoad pathfinder(v, false, 0);
	if (location.layer == RailLayer::Surface && !IsVehicleUnderground(v) && !MayRouteUnderground(v, pathfinder, location.tile)) return false;
	LayeredRoadRoute route = FindLayeredRoadRoute(pathfinder, location, trackdirs);
	path_found = route.found;
	if (route.first == nullptr || (!route.uses_metro && location.layer == RailLayer::Surface && !IsVehicleUnderground(v))) return false;
	choice = route.first->GetTrackdir();
	return true;
}

FindDepotData YapfRoadVehicleFindNearestDepot(const RoadVehicle *v, int max_distance)
{
	if (v->road_layer == RailLayer::Underground) {
		Trackdir trackdir = v->GetVehicleTrackdir();
		if (!IsValidTrackdir(trackdir) || !GetMetroRoadTrackdirs(v->tile, GetRoadTramType(v->roadtype)).Test(trackdir)) return FindDepotData();
		CYapfMetroRoad pathfinder(v, true, max_distance);
		LayeredRoadRoute route = FindLayeredRoadRoute(pathfinder, v->GetRoadLocation(), trackdir);
		if (!route.found) return FindDepotData();
		return FindDepotData(route.last->GetTile(), route.last->cost);
	}

	TileIndex tile = v->tile;
	Trackdir trackdir = v->GetVehicleTrackdir();

	if (!GetTrackdirBitsForRoad(tile, GetRoadTramType(v->roadtype)).Test(trackdir)) {
		return FindDepotData();
	}

	return CYapfRoadAnyDepot::stFindNearestDepot(v, tile, trackdir, max_distance);
}
