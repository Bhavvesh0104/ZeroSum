#include "ZeroSumLobbyGameMode.h"
#include "ZeroSumLobbyGameState.h"
#include "ZeroSumGameInstance.h"
#include "ZeroSumPlayerState.h"

AZeroSumLobbyGameMode::AZeroSumLobbyGameMode()
{
	GameStateClass = AZeroSumLobbyGameState::StaticClass();
	// reusing existing PlayerState to carry the RPCs
	PlayerStateClass = AZeroSumPlayerState::StaticClass(); 
}

void AZeroSumLobbyGameMode::SetClientReady(bool bReady)
{
	if (AZeroSumLobbyGameState* GS = GetGameState<AZeroSumLobbyGameState>())
	{
		GS->bIsClientReady = bReady;
		GS->OnRep_ClientReady(); // Force the multicast on the Listen Server
	}
}

void AZeroSumLobbyGameMode::UpdateSelectedMap(const FString& MapName)
{
	if (AZeroSumLobbyGameState* GS = GetGameState<AZeroSumLobbyGameState>())
	{
		if (!UZeroSumGameInstance::GetLobbyMapNames().Contains(MapName) || GS->SelectedMapName == MapName)
		{
			return;
		}
		GS->SelectedMapName = MapName;
		GS->OnRep_SelectedMap(); // Force the multicast on the Listen Server
	}
}

void AZeroSumLobbyGameMode::StartMatch()
{
	if (AZeroSumLobbyGameState* GS = GetGameState<AZeroSumLobbyGameState>())
	{
		GetWorld()->ServerTravel(UZeroSumGameInstance::GetLobbyMapURL(GS->SelectedMapName));
	}
}
