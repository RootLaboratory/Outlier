#pragma once

#include "CoreTypes.h"

class AShooterCharacter;
class UWorld;

namespace ArenaCapacityBots
{
	// Input counters report requested actions. They are separate from authoritative combat events.
	struct FCounts
	{
		int32 RealPlayers = 0;
		int32 ProxyPawns = 0;
		int32 ActiveRooms = 0;
		int32 AliveEnemies = 0;
		int32 WaveBaselineEnemies = 0;
		int32 ShotInputs = 0;
		int32 ReloadInputs = 0;
		int32 MeleeInputs = 0;
		int32 PartnerSkillInputs = 0;
		int32 PossessionInputs = 0;
		int32 PossessionObserved = 0;
		int32 MoveInputs = 0;
		int32 WaveStarts = 0;
		int32 RestartRequests = 0;
	};

	void Tick(UWorld& World, double Now, bool bAllowProxyPair);
	FCounts Snapshot(UWorld& World);
	bool ManagesProxyDeath(const AShooterCharacter& Shooter);
#if !UE_BUILD_SHIPPING
	bool UsesMixedEnemyWave(const UWorld& World);
#endif
}
