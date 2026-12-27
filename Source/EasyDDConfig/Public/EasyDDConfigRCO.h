#pragma once

#include "CoreMinimal.h"
#include "EasyDDAutoUploadTypes.h"
#include "FGRemoteCallObject.h"
#include "EasyDDConfigRCO.generated.h"

/**
 * Per-player channel for Easy DD Config (SML registers one per player controller).
 * A dedicated server's admin sends a setting they changed in their Mods menu; the server checks the sender's privilege
 * itself and answers with the result, which the admin sees in chat.
 */
UCLASS(NotBlueprintable)
class EASYDDCONFIG_API UEasyDDConfigRCO : public UFGRemoteCallObject
{
	GENERATED_BODY()

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Asks the server to set one setting. Only dedicated servers accept it, and only from an Administrator. */
	UFUNCTION(Server, Reliable, WithValidation)
	void Server_SetConfigValue(const FString& Key, const FString& Value);

	/** The server's answer to Server_SetConfigValue. */
	UFUNCTION(Client, Reliable)
	void Client_ConfigResult(bool bAccepted, const FString& Message);

	// ---- Auto-upload: each player's own lists. Any player may change their own, no privilege needed.
	// Lists travel in parts (FEasyDDAutoUploadSettings::MaxEntriesPerMessage); the server applies an edit only at Commit.

	/** Client: sends the differences between the last known state and Wanted as one edit. False if no state arrived yet. */
	bool SendAutoUploadSettings(const FEasyDDAutoUploadSettings& Wanted);
	/** Server: sends a player's state, in parts. */
	void SendAutoUploadStateToClient(const FEasyDDAutoUploadSettings& Settings, const TArray<FEasyDDKeepAmount>& Keep);

	UFUNCTION(Server, Reliable)
	void Server_AutoUploadBegin();
	UFUNCTION(Server, Reliable, WithValidation)
	void Server_AutoUploadChange(EEasyDDAutoUploadList List, bool bAdd, const TArray<TSubclassOf<UFGItemDescriptor>>& Items);
	UFUNCTION(Server, Reliable)
	void Server_AutoUploadCommit(bool bEnabled, EEasyDDAutoUploadMode Mode);
	UFUNCTION(Server, Reliable)
	void Server_SetAutoUploadExistingItems(bool bExistingItems);
	UFUNCTION(Server, Reliable)
	void Server_ClearAutoUploadKeep();
	UFUNCTION(Server, Reliable)
	void Server_RequestAutoUploadState();

	UFUNCTION(Client, Reliable)
	void Client_AutoUploadStateBegin(bool bEnabled, EEasyDDAutoUploadMode Mode);
	UFUNCTION(Client, Reliable)
	void Client_AutoUploadStateItems(EEasyDDAutoUploadList List, const TArray<TSubclassOf<UFGItemDescriptor>>& Items);
	UFUNCTION(Client, Reliable)
	void Client_AutoUploadStateKeep(const TArray<FEasyDDKeepAmount>& Keep);
	UFUNCTION(Client, Reliable)
	void Client_AutoUploadStateEnd();

	/** Client: the last complete state from the server. */
	bool HasAutoUploadState() const { return bHasAutoUploadState; }
	const FEasyDDAutoUploadSettings& GetAutoUploadSettings() const { return AutoUploadState; }
	const TArray<FEasyDDKeepAmount>& GetAutoUploadKeep() const { return AutoUploadKeep; }
	/** Client: fires each time a complete state arrived. */
	FSimpleMulticastDelegate OnAutoUploadState;

private:
	// Transient UPROPERTYs so the item classes stay loaded while listed here.
	UPROPERTY(Transient)
	FEasyDDAutoUploadSettings AutoUploadState;
	UPROPERTY(Transient)
	TArray<FEasyDDKeepAmount> AutoUploadKeep;
	UPROPERTY(Transient)
	FEasyDDAutoUploadSettings IncomingState;
	UPROPERTY(Transient)
	TArray<FEasyDDKeepAmount> IncomingKeep;
	bool bHasAutoUploadState = false;

	/** Remote call objects need a replicated property (the game's own RCOs carry one too). */
	UPROPERTY(Replicated)
	bool mForceNetField_UEasyDDConfigRCO = false;
};
