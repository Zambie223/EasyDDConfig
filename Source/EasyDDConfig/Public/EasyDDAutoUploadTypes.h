#pragma once

#include "CoreMinimal.h"
#include "Resources/FGItemDescriptor.h"
#include "Templates/SubclassOf.h"
#include "EasyDDAutoUploadTypes.generated.h"


/** Which list decides what moves to the upload slots. */
UENUM()
enum class EEasyDDAutoUploadMode : uint8
{
	/** Only the items on the "Auto-upload" list. */
	OnlyListed = 0,
	/** Everything except the items on the "Never auto-upload" list (and spare equipment or items with state, always). */
	AllExceptProtected = 1,
};

UENUM()
enum class EEasyDDAutoUploadList : uint8
{
	Auto = 0,
	Never = 1,
	/** The server's protected defaults, sent to the client with the state (for Reset to defaults). Never sent by a client. */
	Defaults = 2,
};

/**
 * One player's auto-upload choices, saved per player in the save. The client sends its changes in small parts that the
 * server applies together (see UEasyDDConfigRCO), never as one big message.
 */
USTRUCT()
struct EASYDDCONFIG_API FEasyDDAutoUploadSettings
{
	GENERATED_BODY()

	/** Off until the player turns it on: nothing moves for a player who never opened the feature. */
	UPROPERTY(SaveGame)
	bool bEnabled = false;

	UPROPERTY(SaveGame)
	EEasyDDAutoUploadMode Mode = EEasyDDAutoUploadMode::OnlyListed;

	/** Used by OnlyListed. */
	UPROPERTY(SaveGame)
	TArray<TSubclassOf<UFGItemDescriptor>> AutoUpload;

	/**
	 * Used by AllExceptProtected: the protected defaults with the player's own changes. Not saved: the server works it out
	 * from NeverAdded and NeverRemoved each time, so a default list that changes (a game update, a mod's items, classes
	 * that weren't loaded yet) never leaves a gap stuck in the save (0.4.0-dev.16: a server built 62 defaults where single
	 * player built 77). This is what the client sees and edits; the server turns the edit back into the two lists below.
	 */
	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> NeverUpload;

	/** Items the player added to the Never list that aren't defaults. */
	UPROPERTY(SaveGame)
	TArray<TSubclassOf<UFGItemDescriptor>> NeverAdded;

	/** Defaults the player took off the Never list. */
	UPROPERTY(SaveGame)
	TArray<TSubclassOf<UFGItemDescriptor>> NeverRemoved;

	/** Client only: the server's defaults, sent with the state, so Reset to defaults gives exactly what the server would. */
	UPROPERTY()
	TArray<TSubclassOf<UFGItemDescriptor>> NeverDefaults;

	/** Most entries either list may hold (the base game has about 1,000 items). */
	static constexpr int32 MaxListEntries = 2048;
	/** Most entries in one network message. The engine drops connections over messages above 64 KB, and an item is a path of about 120 bytes. */
	static constexpr int32 MaxEntriesPerMessage = 32;

	TArray<TSubclassOf<UFGItemDescriptor>>& List(const EEasyDDAutoUploadList Which)
	{
		return Which == EEasyDDAutoUploadList::Auto ? AutoUpload : Which == EEasyDDAutoUploadList::Never ? NeverUpload : NeverDefaults;
	}
	const TArray<TSubclassOf<UFGItemDescriptor>>& List(const EEasyDDAutoUploadList Which) const
	{
		return Which == EEasyDDAutoUploadList::Auto ? AutoUpload : Which == EEasyDDAutoUploadList::Never ? NeverUpload : NeverDefaults;
	}
};

/** "Keep this many": set by dragging a stack out of an upload slot, shrinks as the player uses those items. */
USTRUCT()
struct EASYDDCONFIG_API FEasyDDKeepAmount
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	TSubclassOf<UFGItemDescriptor> Item;

	UPROPERTY(SaveGame)
	int32 Amount = 0;
};

/** A player's saved record. Keyed by the online user ID, so it follows the player across sessions of this save. */
USTRUCT()
struct EASYDDCONFIG_API FEasyDDAutoUploadRecord
{
	GENERATED_BODY()

	UPROPERTY(SaveGame)
	FString UserId;

	/** The player's name when the record was last used (for logs and Status only). */
	UPROPERTY(SaveGame)
	FString LastKnownName;

	UPROPERTY(SaveGame)
	FEasyDDAutoUploadSettings Settings;

	UPROPERTY(SaveGame)
	TArray<FEasyDDKeepAmount> Keep;
};
