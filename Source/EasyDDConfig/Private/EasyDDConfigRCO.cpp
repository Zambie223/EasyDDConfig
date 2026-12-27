#include "EasyDDConfigRCO.h"
#include "EasyDDLayoutGuard.h"

#include "EasyDDAdminSync.h"
#include "EasyDDAutoUploadSubsystem.h"
#include "EasyDDConfigLog.h"
#include "EasyDDConfigSubsystem.h"
#include "Engine/World.h"
#include "FGChatManager.h"
#include "FGPlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Net/UnrealNetwork.h"
#include "Resources/FGItemDescriptor.h"
#include "Server/FGDSAuthenticationTypes.h"

void UEasyDDConfigRCO::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UEasyDDConfigRCO, mForceNetField_UEasyDDConfigRCO);
}

bool UEasyDDConfigRCO::Server_SetConfigValue_Validate(const FString& Key, const FString& Value)
{
	// Malformed requests drop the connection; legitimate ones are short. Refusals of well-formed requests happen below.
	return Key.Len() <= 64 && Value.Len() <= 64;
}

void UEasyDDConfigRCO::Server_SetConfigValue_Implementation(const FString& Key, const FString& Value)
{
	UWorld* World = GetWorld();
	AFGPlayerController* Sender = GetOwnerPlayerController();
	const FString Who = (Sender && Sender->PlayerState) ? Sender->PlayerState->GetPlayerName() : FString(TEXT("unknown player"));

	FString Message;
	bool bAccepted = false;
	if (!World || World->GetNetMode() != NM_DedicatedServer)
	{
		Message = TEXT("Refused: only dedicated servers take settings from an admin's menu. A host uses their own Mods menu.");
	}
	else if (!Sender || Sender->GetDSPrivilegeLevel() != EPrivilegeLevel::Administrator)
	{
		Message = TEXT("Refused: only server admins can change the server's Easy DD Config settings.");
	}
	else if (!AEasyDDConfigSubsystem::ReadAllowAdminMenuChanges(World))
	{
		Message = TEXT("Refused: this server's owner has turned off changes from the admin menu (AllowAdminMenuChanges = false).");
	}
	else if (!EasyDD::AdminSync::IsSyncedKey(Key))
	{
		Message = FString::Printf(TEXT("Refused: '%s' can't be changed from the menu."), *Key);
	}
	else
	{
		bAccepted = AEasyDDConfigSubsystem::SetConfigValue(World, Key, Value, Message);
	}
	UE_LOG(LogEasyDDConfig, Log, TEXT("Admin menu request from %s: %s = %s -> %s"), *Who, *Key, *Value, *Message);
	Client_ConfigResult(bAccepted, Message);
}

void UEasyDDConfigRCO::Client_ConfigResult_Implementation(const bool bAccepted, const FString& Message)
{
	UE_LOG(LogEasyDDConfig, Log, TEXT("Server answered: %s"), *Message);
	if (!bAccepted)
	{
		if (AEasyDDConfigSubsystem* Subsystem = AEasyDDConfigSubsystem::Get(GetWorld()))
		{
			Subsystem->OnAdminRequestRefused(); // put the server's values back into the menu
		}
	}
	if (AFGChatManager* Chat = EasyDD::Layout::ChatMessageMatches() ? AFGChatManager::Get(GetWorld()) : nullptr)
	{
		FChatMessageStruct Line;
		Line.MessageType = EFGChatMessageType::CMT_SystemMessage;
		Line.MessageSender = FText::FromString(TEXT("Easy DD Config"));
		Line.MessageText = FText::FromString(bAccepted ? FString::Printf(TEXT("Server: %s"), *Message) : Message);
		Chat->AddChatMessageToReceived(Line);
	}
}

// ------------------------------------------------------------------ auto-upload

namespace EasyDD::RcoDetail // named, not anonymous: unity builds merge files
{
	/** Calls Send with at most MaxEntriesPerMessage entries at a time. */
	template <class T, class F>
	void SendInParts(const TArray<T>& All, F&& Send)
	{
		for (int32 Start = 0; Start < All.Num(); Start += FEasyDDAutoUploadSettings::MaxEntriesPerMessage)
		{
			const int32 Count = FMath::Min(FEasyDDAutoUploadSettings::MaxEntriesPerMessage, All.Num() - Start);
			Send(TArray<T>(All.GetData() + Start, Count));
		}
	}
}

bool UEasyDDConfigRCO::SendAutoUploadSettings(const FEasyDDAutoUploadSettings& Wanted)
{
	if (!bHasAutoUploadState)
	{
		return false;
	}
	Server_AutoUploadBegin();
	for (const EEasyDDAutoUploadList List : {EEasyDDAutoUploadList::Auto, EEasyDDAutoUploadList::Never})
	{
		const TArray<TSubclassOf<UFGItemDescriptor>>& Now = AutoUploadState.List(List);
		const TArray<TSubclassOf<UFGItemDescriptor>>& New = Wanted.List(List);
		const TSet<TSubclassOf<UFGItemDescriptor>> NowSet(Now);
		const TSet<TSubclassOf<UFGItemDescriptor>> NewSet(New);
		EasyDD::RcoDetail::SendInParts(NowSet.Difference(NewSet).Array(), [&](const TArray<TSubclassOf<UFGItemDescriptor>>& Part) { Server_AutoUploadChange(List, false, Part); });
		EasyDD::RcoDetail::SendInParts(NewSet.Difference(NowSet).Array(), [&](const TArray<TSubclassOf<UFGItemDescriptor>>& Part) { Server_AutoUploadChange(List, true, Part); });
	}
	Server_AutoUploadCommit(Wanted.bEnabled, Wanted.Mode);
	return true;
}

void UEasyDDConfigRCO::SendAutoUploadStateToClient(const FEasyDDAutoUploadSettings& Settings, const TArray<FEasyDDKeepAmount>& Keep)
{
	Client_AutoUploadStateBegin(Settings.bEnabled, Settings.Mode);
	// The defaults too, so the client's Reset to defaults gives exactly the server's list.
	for (const EEasyDDAutoUploadList List : {EEasyDDAutoUploadList::Auto, EEasyDDAutoUploadList::Never, EEasyDDAutoUploadList::Defaults})
	{
		EasyDD::RcoDetail::SendInParts(Settings.List(List), [&](const TArray<TSubclassOf<UFGItemDescriptor>>& Part) { Client_AutoUploadStateItems(List, Part); });
	}
	EasyDD::RcoDetail::SendInParts(Keep, [&](const TArray<FEasyDDKeepAmount>& Part) { Client_AutoUploadStateKeep(Part); });
	Client_AutoUploadStateEnd();
}

void UEasyDDConfigRCO::Server_AutoUploadBegin_Implementation()
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(GetWorld()))
	{
		Subsystem->BeginEdit(GetOwnerPlayerController());
	}
}

bool UEasyDDConfigRCO::Server_AutoUploadChange_Validate(const EEasyDDAutoUploadList List, bool, const TArray<TSubclassOf<UFGItemDescriptor>>& Items)
{
	// Our own client never exceeds these; entries that aren't items are dropped one by one when staged.
	return (List == EEasyDDAutoUploadList::Auto || List == EEasyDDAutoUploadList::Never) && Items.Num() <= FEasyDDAutoUploadSettings::MaxEntriesPerMessage;
}

void UEasyDDConfigRCO::Server_AutoUploadChange_Implementation(const EEasyDDAutoUploadList List, const bool bAdd, const TArray<TSubclassOf<UFGItemDescriptor>>& Items)
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(GetWorld()))
	{
		Subsystem->StageChange(GetOwnerPlayerController(), List, bAdd, Items);
	}
}

void UEasyDDConfigRCO::Server_AutoUploadCommit_Implementation(const bool bEnabled, const EEasyDDAutoUploadMode Mode)
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(GetWorld()))
	{
		Subsystem->CommitEdit(GetOwnerPlayerController(), bEnabled, Mode);
	}
}

void UEasyDDConfigRCO::Server_SetAutoUploadExistingItems_Implementation(const bool bExistingItems)
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(GetWorld()))
	{
		Subsystem->SetPlayerExistingItems(GetOwnerPlayerController(), bExistingItems);
	}
}

void UEasyDDConfigRCO::Server_ClearAutoUploadKeep_Implementation()
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(GetWorld()))
	{
		Subsystem->ClearKeepAmounts(GetOwnerPlayerController());
	}
}

void UEasyDDConfigRCO::Server_RequestAutoUploadState_Implementation()
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(GetWorld()))
	{
		Subsystem->SendStateTo(GetOwnerPlayerController());
	}
}

void UEasyDDConfigRCO::Client_AutoUploadStateBegin_Implementation(const bool bEnabled, const EEasyDDAutoUploadMode Mode)
{
	IncomingState = FEasyDDAutoUploadSettings();
	IncomingState.bEnabled = bEnabled;
	IncomingState.Mode = Mode;
	IncomingKeep.Reset();
}

void UEasyDDConfigRCO::Client_AutoUploadStateItems_Implementation(const EEasyDDAutoUploadList List, const TArray<TSubclassOf<UFGItemDescriptor>>& Items)
{
	for (const TSubclassOf<UFGItemDescriptor>& Item : Items)
	{
		if (Item && IncomingState.List(List).Num() < FEasyDDAutoUploadSettings::MaxListEntries) // an item this client doesn't know arrives null
		{
			IncomingState.List(List).AddUnique(Item);
		}
	}
}

void UEasyDDConfigRCO::Client_AutoUploadStateKeep_Implementation(const TArray<FEasyDDKeepAmount>& Keep)
{
	IncomingKeep.Append(Keep);
}

void UEasyDDConfigRCO::Client_AutoUploadStateEnd_Implementation()
{
	AutoUploadState = MoveTemp(IncomingState);
	AutoUploadKeep = MoveTemp(IncomingKeep);
	bHasAutoUploadState = true;
	OnAutoUploadState.Broadcast();
}
