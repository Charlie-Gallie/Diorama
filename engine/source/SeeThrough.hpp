#pragma once

#include "solar/core/DVec3.hpp"
#include "solar/render/SeeThroughView.hpp"
#include "world/CharacterMotor.hpp"

#include <cstdint>
#include <future>
#include <vector>

namespace solar
{
	struct CameraBasis;

	namespace world
	{
		class Terrain;
	}

	// One look at the blocks around the player, working out which to fade. Everything it needs is copied in by
	// Prepare, so Run can be on another thread
	class SeeThroughSearch
	{
	public:
		SeeThroughSearch();

		void Prepare(const world::Terrain& in_terrain, const DVec3& in_feet, const DVec3& in_camera, const CameraBasis& in_basis);
		void Run();

		// The results. How far each cell should fade and how well the player sees into it, 0 to 255, and
		// which air has something over it
		std::vector<uint8_t> fadeTarget;
		std::vector<uint8_t> seenTarget;
		std::vector<uint8_t> covered;

		glm::i64vec3 minBlock = { 0, 0, 0 };

		// Where sunlight comes into the room from, in metres
		float ceiling = 0.0f;
		bool hasCeiling = false;

		// Whether something hid the player last time, since once may only be passing a post
		bool wasHidden = false;

		// How long the last run took, in milliseconds
		float time = 0.0f;

	private:
		// The depths of the nearest and furthest things the player can see in this direction, and how strongly
		// they should be shown. Laid out as the camera sees it, about a block to a texel
		struct ViewTexel
		{
			float nearest;
			float furthest;
			uint8_t level;
		};

		void GatherBlocks(const world::Terrain& in_terrain);
		void FindCovered();
		void FindVisible(const IVec3& in_eye);
		void FindSeen(const IVec3& in_eye);
		int FindCeiling(const IVec3& in_eye) const;
		bool IsIndoors(const IVec3& in_eye) const;

		void ClearViewMap();
		void AddToViewMap(int in_x, int in_y, int in_z, uint8_t in_level);
		void SpreadViewMap();
		bool IsFacingSeen(int in_x, int in_y, int in_z) const;
		bool IsOuterWall(int in_x, int in_y, int in_z) const;
		void FadeInFrontOfViewMap(int in_overhead);

		// Fades everything joined together over the player's head from in_fromY up, so a roof goes as a whole
		void FadeRoof(int in_fromY);

		// Fades whatever hides the player and is still solid
		void FadeWhatHides(bool in_isIndoors);

		bool FindBlocker(const Vec3& in_from, IVec3& out_block) const;

		// Fades solid cells joined to the seeds within the limits, passing over any already visited. With
		// in_mayBeGround, nothing fades if what they are joined to turns out to be the ground rather than
		// something standing on it. in_keepFacing leaves out blocks seen from inside, such as the far wall of
		// the room
		bool FadeJoined(std::vector<int>& inout_seeds, const IVec3& in_min, const IVec3& in_max, float in_maxDepth, bool in_mayBeGround, bool in_keepFacing);

		float DepthOf(int in_x, int in_y, int in_z) const;

		std::vector<uint8_t> solid;
		std::vector<uint8_t> visible;
		std::vector<uint8_t> visited;
		std::vector<ViewTexel> viewMap;
		std::vector<ViewTexel> spreadMap;
		std::vector<int> joined;

		// All in blocks from the corner of the box
		IVec3 feet = { 0, 0, 0 };
		Vec3 cameraPosition = { 0.0f, 0.0f, 0.0f };
		Vec3 forward = { 0.0f, 0.0f, 0.0f };
		Vec3 right = { 0.0f, 0.0f, 0.0f };
		Vec3 up = { 0.0f, 0.0f, 0.0f };
		float viewScale = 1.0f;
	};

	// Fades whatever hides the player, going by the blocks alone, so it treats a generated house, a cave and
	// something a player built the same way.
	//
	// Indoors, it finds the space the player can see from where they stand, through open doorways too, and
	// fades whatever is between that and the camera. Outdoors it does nothing until something hides the
	// player, then fades that whole thing.
	//
	// All of it happens in a box of fixed size around the player, so a huge cave costs what a small one does
	class SeeThrough
	{
	public:
		SeeThrough();
		~SeeThrough();

		// The search holds on to this object from its own thread
		SeeThrough(const SeeThrough&) = delete;
		SeeThrough& operator=(const SeeThrough&) = delete;

		// in_feet is the centre of the base of the player. The search runs up to ten times a second and the
		// fading every frame
		void Update(const world::Terrain& in_terrain, const DVec3& in_feet, const DVec3& in_camera, const CameraBasis& in_basis, float in_opacity, float in_deltaTime);

		// Shows the world as it is, at once
		void Reset();

		const SeeThroughView& GetView() const { return view; }

		// The first block along a ray from the camera that is not being seen through
		bool Raycast(const world::Terrain& in_terrain, const DVec3& in_origin, const DVec3& in_direction, double in_maxDistance, world::BlockHit& out_hit) const;

	private:
		void TakeResult();
		void MoveBox(const glm::i64vec3& in_minBlock);
		void PackCell(int in_index);

		SeeThroughSearch search;
		std::future<void> running;
		float sinceSearch = 1.0f;

		// Where each cell is, 0 to 255, and where it is heading
		std::vector<uint8_t> fade;
		std::vector<uint8_t> seen;
		std::vector<uint8_t> fadeTarget;
		std::vector<uint8_t> seenTarget;
		std::vector<uint8_t> covered;

		// The cells not there yet
		std::vector<int> changing;

		std::vector<uint8_t> cells;
		std::vector<uint8_t> moved;

		glm::i64vec3 minBlock = { 0, 0, 0 };
		bool hasBox = false;
		bool hasCeiling = false;
		float ceilingTarget = 0.0f;

		SeeThroughView view;
	};
}
