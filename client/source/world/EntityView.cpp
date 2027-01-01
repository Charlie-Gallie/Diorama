#include "world/EntityView.hpp"

#include <algorithm>
#include <cstddef>

namespace solar::world
{
	namespace
	{
		// How long the connection has to stay better before playback catches up, in ticks. Between one and two of these
		constexpr int measuredSteps = 120;

		// How much faster than real time it catches up, which is too little to notice
		constexpr double catchUpRate = 0.05;
	}

	void EntityView::Receive(const net::Entities& in_message)
	{
		// Overtaken by newer news on the way, which had everything in this one
		if (in_message.tick <= newestTick)
		{
			return;
		}

		for (const ModelName& model : in_message.changes.models)
		{
			modelNames.try_emplace(model.model, model.name);
		}

		for (const EntityState& state : in_message.changes.changed)
		{
			std::vector<Moment>& moments = copies[state.entity.value].moments;

			if (moments.empty() == false)
			{
				// Said again until the server knows that it has arrived
				if (moments.back().state == state)
				{
					continue;
				}

				// The last news did not mention it, so it was still like that then, and has only moved since
				if (moments.back().tick < newestTick)
				{
					moments.push_back({ .tick = newestTick, .state = moments.back().state });
				}
			}

			moments.push_back({ .tick = in_message.tick, .state = state });
		}

		for (const Entity destroyed : in_message.changes.destroyed)
		{
			const auto found = copies.find(destroyed.value);

			if (found != copies.end() && found->second.goneTick == 0)
			{
				found->second.goneTick = in_message.tick;
			}
		}

		playerMoments.push_back({ .tick = in_message.tick, .entity = in_message.player, .character = in_message.character });
		newestTick = in_message.tick;
	}

	void EntityView::Step(EntityStore& inout_entities)
	{
		++steps;

		inout_entities.BeginTick();

		if (newestTick > 0)
		{
			ChooseTick();

			std::erase_if(copies, [&](auto& inout_entry)
			{
				return Play(inout_entry.second, inout_entities) == false;
			});

			PlayPlayer(inout_entities);
		}

		inout_entities.EndTick();
	}

	Entity EntityView::FindServerEntity(Entity in_entity) const
	{
		if (in_entity.IsValid() == false)
		{
			return {};
		}

		const auto found = std::find_if(copies.begin(), copies.end(), [in_entity](const auto& in_entry)
		{
			return in_entry.second.entity == in_entity;
		});

		return found != copies.end() ? Entity{ found->first } : Entity{};
	}

	void EntityView::ChooseTick()
	{
		// Both clocks run at the same rate, so this only changes when something is held up or lost
		const double wait = static_cast<double>(steps) - static_cast<double>(newestTick);

		if (hasStarted == false)
		{
			hasStarted = true;
			delay = wait;
			longestWait = wait;
			longestWaitBefore = wait;
		}

		if (++stepsMeasured >= measuredSteps)
		{
			stepsMeasured = 0;
			longestWaitBefore = longestWait;
			longestWait = wait;
		}

		longestWait = std::max(longestWait, wait);

		// Running out of news stops playback where it is, and it goes on from there rather than jumping ahead
		delay = std::max({ wait, longestWait, longestWaitBefore, delay - catchUpRate });
		playedTick = std::max(playedTick, static_cast<double>(steps) - delay);
	}

	bool EntityView::Play(Copy& inout_copy, EntityStore& inout_entities) const
	{
		std::vector<Moment>& moments = inout_copy.moments;

		if (inout_copy.goneTick > 0 && static_cast<double>(inout_copy.goneTick) <= playedTick)
		{
			inout_entities.Destroy(inout_copy.entity);
			return false;
		}

		// The last moment that has been played back is where it is now, on its way to the next
		size_t current = 0;

		while (current + 1 < moments.size() && static_cast<double>(moments[current + 1].tick) <= playedTick)
		{
			++current;
		}

		moments.erase(moments.begin(), moments.begin() + static_cast<std::ptrdiff_t>(current));

		if (static_cast<double>(moments.front().tick) > playedTick)
		{
			return true;
		}

		EntityState state = moments.front().state;

		// Nothing is drawn on its way between two places that it jumped between
		if (moments.size() > 1 && moments[1].state.teleports == state.teleports)
		{
			const double from = static_cast<double>(moments[0].tick);
			const double to = static_cast<double>(moments[1].tick);

			if (playedTick > from)
			{
				state.transform = Interpolate(state.transform, moments[1].state.transform, static_cast<float>((playedTick - from) / (to - from)));
			}
		}

		const bool isNew = inout_copy.entity.IsValid() == false;

		if (isNew)
		{
			inout_copy.entity = inout_entities.Spawn(engineOwner);
		}
		else if (state == inout_copy.shown)
		{
			return true;
		}

		if (isNew || state.teleports != inout_copy.shown.teleports)
		{
			inout_entities.Teleport(inout_copy.entity, state.transform);
		}
		else
		{
			inout_entities.SetTransform(inout_copy.entity, state.transform);
			inout_entities.AddClimb(inout_copy.entity, state.climbed - inout_copy.shown.climbed);
		}

		if (isNew || state.model != inout_copy.shown.model)
		{
			const auto name = modelNames.find(state.model);
			inout_entities.SetModel(inout_copy.entity, name != modelNames.end() ? inout_entities.FindOrAddModel(name->second) : noModel);
		}

		inout_copy.shown = state;

		return true;
	}

	void EntityView::PlayPlayer(EntityStore& inout_entities)
	{
		size_t current = 0;

		while (current + 1 < playerMoments.size() && static_cast<double>(playerMoments[current + 1].tick) <= playedTick)
		{
			++current;
		}

		playerMoments.erase(playerMoments.begin(), playerMoments.begin() + static_cast<std::ptrdiff_t>(current));

		if (playerMoments.empty())
		{
			return;
		}

		const auto found = copies.find(playerMoments.front().entity.value);
		player = found != copies.end() ? found->second.entity : Entity{};
		inout_entities.SetCharacterState(player, playerMoments.front().character);
	}
}
