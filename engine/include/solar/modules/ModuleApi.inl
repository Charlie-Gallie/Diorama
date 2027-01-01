// Every engine function a module can call. Nothing else is reachable from a module.
//
// To make a function callable from modules, add a line here and include its header in
// engine/source/modules/ModuleApiHeaders.hpp. A module then calls it through the engine's own header, exactly
// as engine code does. If a line is missing, the module refuses to load and the log says which line
// to add. A type that cannot cross yet is a compile error pointing at the line that uses it.
// The call command of the console can call it as well.
//
// Not an ordinary header, which is why it has no #pragma once: a file defines both, includes
// this and undefines them again, and each line becomes whatever that file needs

// SOLAR_API_ANYWHERE is for the few that a module making terrain can call too. Those run on several threads
// while the game goes on, so they can only use what never changes or looks after itself

SOLAR_API_ANYWHERE(solar::log::Write)

SOLAR_API(solar::commands::detail::RegisterFunction)
SOLAR_API(solar::commands::detail::SendReply)

SOLAR_API(solar::world::Spawn)
SOLAR_API(solar::world::Destroy)
SOLAR_API(solar::world::IsAlive)
SOLAR_API(solar::world::SetTransform)
SOLAR_API(solar::world::GetTransform)
SOLAR_API(solar::world::Teleport)
SOLAR_API(solar::world::SetModel)
SOLAR_API(solar::world::MoveCharacter)
SOLAR_API(solar::world::FindGround)
SOLAR_API(solar::world::GetBlock)
SOLAR_API(solar::world::SetBlock)

SOLAR_API_ANYWHERE(solar::world::FindBlockType)
SOLAR_API_ANYWHERE(solar::world::SetChunk)
SOLAR_API_ANYWHERE(solar::world::GetSeed)

SOLAR_API(solar::player::GetInput)
SOLAR_API(solar::player::GetActionCount)
SOLAR_API(solar::player::GetAction)
SOLAR_API(solar::player::SetHeldBlock)
SOLAR_API(solar::player::GetHeldBlock)
SOLAR_API(solar::player::SetControlled)
SOLAR_API(solar::player::GetControlled)
