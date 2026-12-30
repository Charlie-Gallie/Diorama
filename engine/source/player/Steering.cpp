#include "player/Steering.hpp"

#include "solar/core/Spring.hpp"

#include <algorithm>
#include <cmath>

namespace solar::player
{
	namespace
	{
		constexpr float tick = static_cast<float>(world::tickSeconds);

		// How far apart the ways the camera rests at are, in degrees
		constexpr float wayStep = 45.0f;

		// How quickly the camera glides to where it is going, per second: usually, right round behind somebody, which would be a
		// jolt at the same rate, and to line up with a wall, which no key asked for
		constexpr float glideAsked = 12.0f;
		constexpr float glideRound = 8.0f;
		constexpr float glideToWall = 8.0f;

		// Once the camera follows a turn, how long in seconds until the turn goes on by itself, and until it does so at full
		// speed. In between is the time to let go for a turn of one step
		constexpr float goOnAfter = 0.12f;
		constexpr float goOnFully = 0.3f;
		constexpr float turnResponse = 12.0f;

		// How much slower that is with W held too, which makes the circle a wide one
		constexpr float wideShare = 0.7f;

		// Slower than this, in metres per second, it goes round more slowly as well, and not at all standing still
		constexpr float fullTurnSpeed = 4.0f;

		// Two keys pressed together for less than this, in seconds, are a finger on its way from one to the other
		constexpr float rolled = 0.15f;

		// How quickly time spent pressing a key drains away once it is let go, per second
		constexpr float pushDrain = 4.0f;

		// How long S is held before the camera comes round, in seconds, so a step back does not flip the view
		constexpr float turnBackAfter = 0.5f;

		// How long a wall is touched before a turn follows it, in seconds, and before somebody walking straight on is lined up
		// with it, which is long enough to brush past a corner or a tree
		constexpr float touchTime = 0.1f;
		constexpr float lineUpAfter = 0.35f;

		// Closer than this to straight at a wall is pushing against it, as the sine of the angle
		constexpr float pushingWithin = 0.45f;

		// Falling for longer than this, in seconds, is being in the air rather than going down stairs
		constexpr float fallTime = 0.25f;

		// How far ahead a turn that goes on is looked at, in seconds, and how long a key is held until it probably is one
		constexpr float turnAhead = 0.4f;
		constexpr float likelyTurn = 0.11f;
		constexpr float likelyTurnBack = 0.3f;

		float Snap(float in_degrees)
		{
			return std::round(in_degrees / wayStep) * wayStep;
		}

		// The same way as in_degrees, by the short way round from in_near
		float Nearest(float in_degrees, float in_near)
		{
			return in_near + std::remainder(in_degrees - in_near, 360.0f);
		}

		// The grid line that W walks along with the camera facing some way. Looking diagonally two of them are as close, and it
		// is always the one going up and to the right
		float FindGridLine(float in_view)
		{
			return std::round((in_view + 22.5f) / 90.0f) * 90.0f;
		}

		// Along x and z
		Vec2 GetDirection(float in_degrees)
		{
			return { glm::sin(glm::radians(in_degrees)), -glm::cos(glm::radians(in_degrees)) };
		}

		bool IsInAir(const world::CharacterState& in_character)
		{
			return in_character.isJumping || in_character.airTime > fallTime;
		}
	}

	void Steering::Tick(const WalkKeys& in_keys, const world::CharacterState& in_character, const FollowCameraSettings& in_settings)
	{
		KeepSmall();
		viewBefore = view;
		restsOnEightWays = in_settings.restsOnEightWays;

		const float rest = GetRest();
		const IVec2 before = way;
		way = ChooseWay(in_keys, before);

		// Let go and pressed again within a tick
		const bool isPressedAgain = way.x != 0 && way.x == before.x && (way.x > 0 ? in_keys.right : in_keys.left).presses > 0;
		const bool isOther = way != before || isPressedAgain;

		hasChanged = isOther && IsMoving();

		if (in_settings.swingsBehind == false || in_settings.walkAlongGrid)
		{
			// The camera stays put and the keys go by where it is
			target = rest;
			turn = {};
			wall = {};

			if (IsMoving())
			{
				heading = (in_settings.walkAlongGrid ? FindGridLine(target) : view) + glm::degrees(std::atan2(static_cast<float>(way.x), static_cast<float>(way.y)));
			}
		}
		else
		{
			if (isOther)
			{
				ChangeWay(before, isPressedAgain, rest);
			}

			FeelWalls(in_character);
			Follow(in_character, in_settings);
		}

		const float slowest = std::min(glideRate, glideRound);
		StepSpring(view, viewSpeed, target, glm::mix(glideRate, slowest, glm::smoothstep(45.0f, 180.0f, std::fabs(target - view))), tick);
	}

	void Steering::ChangeWay(const IVec2& in_before, bool in_isPressedAgain, float in_rest)
	{
		// The same side with W added or let go carries on round from wherever it has got to
		if (turn.isMeant && way.x == in_before.x && way.y >= 0 && in_before.y >= 0 && in_isPressedAgain == false)
		{
			turn.sinceForward = way.y > 0 ? 0.0f : rolled;
			turn.restBeforeForward = in_rest;
			return;
		}

		// Rolling a finger from A or D onto W presses both for a moment, which was not to turn any further
		const float rest = way.x == 0 && way.y > 0 && turn.isMeant && turn.sinceForward < rolled ? turn.restBeforeForward : in_rest;

		if (way.y >= 0)
		{
			isRound = false;
			backTime = 0.0f;
		}

		target = rest;
		glideRate = glideAsked;
		turn = {};
		wall = {};

		if (IsMoving() == false)
		{
			return;
		}

		const int ahead = isRound ? -way.y : way.y;

		if (way.x == 0)
		{
			heading = ahead > 0 ? rest : rest + 180.0f;
			return;
		}

		const float side = static_cast<float>(way.x);

		heading = rest + side * (90.0f - 45.0f * static_cast<float>(ahead));

		if (restsOnEightWays)
		{
			heading = Snap(heading);
		}

		turn.side = way.x;
		turn.from = rest;
		turn.least = (heading - rest) * side;

		if (pushSide != way.x)
		{
			pushSide = way.x;
			push = 0.0f;
		}
	}

	void Steering::FeelWalls(const world::CharacterState& in_character)
	{
		const Vec2 going = GetDirection(heading);
		const bool isBlockedX = in_character.wallX * going.x < -0.1f;
		const bool isBlockedZ = in_character.wallZ * going.y < -0.1f;

		// Whatever it was before stays in the air, where a wall comes and goes
		if (IsMoving() && IsInAir(in_character))
		{
			return;
		}

		Wall now;

		if (IsMoving() && (isBlockedX || isBlockedZ))
		{
			const Vec2 wallX = { in_character.wallX, 0.0f };
			const Vec2 wallZ = { 0.0f, in_character.wallZ };
			const Vec2 looking = GetDirection(wall.isThere ? wall.view : view);

			// In a corner it is whichever of the two walls was being gone by already, or is faced the most
			const bool isX = isBlockedX && (isBlockedZ == false || glm::dot(looking, wallX) < glm::dot(looking, wallZ));
			const Vec2 along = isX ? Vec2(0.0f, going.y) : Vec2(going.x, 0.0f);

			now.isThere = true;
			now.normal = isX ? wallX : wallZ;
			now.isPushing = (isBlockedX && isBlockedZ) || glm::length(along) <= pushingWithin;

			const Vec2 faced = now.isPushing ? -now.normal : along;
			now.view = Nearest(glm::degrees(std::atan2(faced.x, -faced.y)), heading);

			const bool isSame = wall.isThere && std::fabs(std::remainder(now.view - wall.view, 360.0f)) < 1.0f;

			now.time = isSame ? wall.time + tick : tick;
		}

		wall = now;
	}

	void Steering::Follow(const world::CharacterState& in_character, const FollowCameraSettings& in_settings)
	{
		const bool isInAir = IsInAir(in_character);

		if (turn.side == 0)
		{
			push *= std::exp(-pushDrain * tick);
		}
		else if (isInAir == false)
		{
			push += tick;
		}

		if (way.y < 0 && isInAir == false)
		{
			backTime += tick;
		}

		const bool canFollowBack = way.y >= 0 || isRound || backTime >= turnBackAfter;

		if (turn.side != 0)
		{
			if (turn.isMeant == false && push >= in_settings.tapTime && canFollowBack)
			{
				turn.isMeant = true;
				isRound = way.y < 0;
			}

			if (turn.isMeant)
			{
				TurnOn(in_character, in_settings);
			}
		}
		else if (way.y < 0 && isRound == false)
		{
			if (canFollowBack)
			{
				isRound = true;
				target = heading;
				glideRate = glideAsked;
			}
		}
		else if (in_settings.alignToWalls && wall.time >= lineUpAfter)
		{
			heading = wall.view;
			target = wall.view;
			glideRate = glideToWall;
		}
	}

	void Steering::TurnOn(const world::CharacterState& in_character, const FollowCameraSettings& in_settings)
	{
		turn.time += tick;
		turn.sinceForward += tick;
		turn.isAtWall = in_settings.alignToWalls && wall.time >= touchTime;

		float wanted = 0.0f;

		if (turn.isAtWall && wall.isPushing)
		{
			// Facing it is as far round as they get, until they walk some other way
			heading = wall.view;
			turn.rate = 0.0f;
		}
		else if (IsInAir(in_character) == false && (way.y == 0 || IsWallOnSide(turn.side) == false))
		{
			const float speed = static_cast<float>(std::hypot(in_character.velocity.x, in_character.velocity.z));

			wanted = static_cast<float>(turn.side) * in_settings.turnSpeed * (way.y != 0 ? wideShare : 1.0f);
			wanted *= glm::smoothstep(goOnAfter, goOnFully, turn.time) * std::min(speed / fullTurnSpeed, 1.0f);
		}

		turn.rate += (wanted - turn.rate) * (1.0f - std::exp(-turnResponse * tick));
		heading += turn.rate * tick;

		// Along a wall the way walked is not the way they get anywhere
		target = turn.isAtWall ? wall.view : heading;
	}

	bool Steering::IsWallOnSide(int in_side) const
	{
		const Vec2 across = GetDirection(heading + 90.0f * static_cast<float>(in_side));

		return wall.isThere && glm::dot(across, wall.normal) < -0.01f;
	}

	float Steering::GetRest() const
	{
		if (turn.isMeant == false || turn.isAtWall)
		{
			return target;
		}

		if (restsOnEightWays == false)
		{
			// With W held it slows down from where it is, so any angle can be steered to. Otherwise nobody is steering, and it
			// goes right behind the way they went
			return way.y > 0 ? view + viewSpeed / glideAsked : heading;
		}

		// The camera is some way behind the player all through a turn, and a key is let go when either looks right, so it is
		// judged from between the two
		const float side = static_cast<float>(turn.side);
		const float turned = ((view + heading) * 0.5f - turn.from) * side;

		return Snap(turn.from + side * std::max(turn.least, turned));
	}

	float Steering::GetTurnAhead() const
	{
		float to = turn.isMeant && restsOnEightWays == false ? target : GetRest();

		const bool isAboutToTurn = turn.side != 0 && turn.isMeant == false && way.y >= 0 && push >= likelyTurn;
		const bool isAboutToComeRound = way.y < 0 && isRound == false && backTime >= likelyTurnBack;

		if (isAboutToTurn || isAboutToComeRound)
		{
			to = heading;
		}

		return to - view + turn.rate * turnAhead;
	}

	void Steering::SetView(float in_degrees)
	{
		const float to = Nearest(in_degrees, GetRest());

		TurnBy(to - GetRest());
		target = to;
		view = to;
		viewBefore = to;
		viewSpeed = 0.0f;
	}

	void Steering::GlideTo(float in_degrees)
	{
		TurnBy(Nearest(in_degrees, GetRest()) - GetRest());
	}

	void Steering::TurnBySteps(int in_steps, float in_step)
	{
		const float rest = GetRest();

		TurnBy(Snap(rest + static_cast<float>(in_steps) * in_step) - rest);
	}

	void Steering::TurnBy(float in_degrees)
	{
		target += in_degrees;
		heading += in_degrees;
		turn.from += in_degrees;
		turn.restBeforeForward += in_degrees;
		turn.isAtWall = false;
		wall = {};
		glideRate = glideAsked;
	}

	void Steering::TurnFreely(float in_degrees)
	{
		TurnBy(in_degrees);
		view += in_degrees;
		viewBefore += in_degrees;
	}

	void Steering::TurnBehindLook(float in_degrees, bool in_isSnapped)
	{
		const float rest = GetRest();

		TurnBy(in_isSnapped ? Snap(rest + in_degrees) - rest : in_degrees);
	}

	void Steering::TakeOver(float in_degrees, float in_speed)
	{
		view += in_degrees;
		viewBefore += in_degrees;
		viewSpeed += in_speed;
	}

	// Angles are added up rather than wrapped, so everything goes round the same way, and are brought back once they get large
	void Steering::KeepSmall()
	{
		const float extra = std::trunc(target / 360.0f) * 360.0f;

		for (float* const angle : { &target, &heading, &view, &viewBefore, &turn.from, &turn.restBeforeForward, &wall.view })
		{
			*angle -= extra;
		}
	}
}
