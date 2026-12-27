#pragma once

#include "CoreMinimal.h"
#include "EasyDDAutoUploadTypes.h"
#include "FGSaveInterface.h"
#include "Subsystem/ModSubsystem.h"
#include "EasyDDAutoUploadSubsystem.generated.h"

class AFGCharacterPlayer;
class AFGPlayerController;
class APlayerController;
class UFGInventoryComponent;
class UFGItemDescriptor;

/** Listens to one player character's main and upload inventories and tells the subsystem (server only). */
UCLASS(Transient)
class UEasyDDAutoUploadListener : public UObject
{
	GENERATED_BODY()

public:
	TWeakObjectPtr<class AEasyDDAutoUploadSubsystem> Owner;
	TWeakObjectPtr<AFGCharacterPlayer> Character;
	TWeakObjectPtr<UFGInventoryComponent> Main;
	TWeakObjectPtr<UFGInventoryComponent> Upload;

	void Bind();
	void Unbind();

	UFUNCTION()
	void OnMainAdded(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumAdded, UFGInventoryComponent* SourceInventory);
	UFUNCTION()
	void OnMainRemoved(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumRemoved, UFGInventoryComponent* TargetInventory);
	UFUNCTION()
	void OnUploadRemoved(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumRemoved, UFGInventoryComponent* TargetInventory);
};

/**
 * Auto-upload: moves items a player picks up into their upload-to-depot slots, by the player's own list.
 *
 * Server only (single player, listen host or dedicated server); the moves replicate as normal inventory changes. Each
 * player's choices are saved in this save under their online user ID, so every player keeps their own lists.
 * Inventory changes only mark the player; one pass per player runs on the next short timer, so a big dismantle refund
 * costs one pass, not hundreds.
 */
UCLASS()
class EASYDDCONFIG_API AEasyDDAutoUploadSubsystem : public AModSubsystem, public IFGSaveInterface
{
	GENERATED_BODY()

public:
	AEasyDDAutoUploadSubsystem();

	/** The subsystem in this world, or null (main menu, clients). */
	static AEasyDDAutoUploadSubsystem* Get(UWorld* World);

	// Requests from a player (through UEasyDDConfigRCO, or directly for the listen host / single player)
	// An edit is staged (begin, changes) and applied as a whole by CommitEdit, so no pass ever sees half of it.
	void BeginEdit(AFGPlayerController* Sender);
	void StageChange(AFGPlayerController* Sender, EEasyDDAutoUploadList List, bool bAdd, const TArray<TSubclassOf<UFGItemDescriptor>>& Items);
	void CommitEdit(AFGPlayerController* Sender, bool bEnabled, EEasyDDAutoUploadMode Mode);
	void SetPlayerExistingItems(AFGPlayerController* Sender, bool bExistingItems);
	void ClearKeepAmounts(AFGPlayerController* Sender);
	void SendStateTo(AFGPlayerController* PlayerController);

	/** The largest upload slot total this mod reached in this save; slots above it aren't ours and are never removed. */
	void NoteUploadSlotTotal(int32 Total) { LargestUploadSlotTotal = FMath::Max(LargestUploadSlotTotal, Total); }
	int32 GetLargestUploadSlotTotal() const { return LargestUploadSlotTotal; }

	void DescribeStatus(TArray<FString>& OutLines) const;

	// Listener callbacks
	void NotifyMainAdded(AFGCharacterPlayer* Character, UClass* ItemClass, int32 NumAdded, bool bFromUploadSlot);
	void NotifyMainRemoved(AFGCharacterPlayer* Character, UClass* ItemClass);
	void NotifyUploadRemoved(AFGCharacterPlayer* Character);

	// IFGSaveInterface: saved only once some player has a record or extra slots were used.
	virtual void PreSaveGame_Implementation(int32 SaveVersion, int32 GameVersion) override {}
	virtual void PostSaveGame_Implementation(int32 SaveVersion, int32 GameVersion) override {}
	virtual void PreLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override {}
	virtual void PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override;
	virtual void GatherDependencies_Implementation(TArray<UObject*>& OutDependentObjects) override {}
	virtual bool NeedTransform_Implementation() override { return false; }
	virtual bool ShouldSave_Implementation() const override { return Records.Num() > 0 || LargestUploadSlotTotal > 0; }

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** Per character, this session only. */
	struct FRuntime
	{
		FString UserId;
		bool bDirty = true;
		/** Items that arrived since the last pass (for the "only new items" timing). */
		TMap<TWeakObjectPtr<UClass>, int32> Arrivals;
		/** Items that left the main inventory; their keep amounts are checked on the next pass timer (see NotifyMainRemoved). */
		TSet<TWeakObjectPtr<UClass>> ClampPending;
	};

	void OnBindScan();
	void OnPassTimer();
	void RunPass(AFGCharacterPlayer* Character, FRuntime& Runtime);
	bool IsHostAllowing() const;

	FString UserIdOf(const AFGCharacterPlayer* Character) const;
	FString UserIdOf(const AFGPlayerController* PlayerController) const;
	FEasyDDAutoUploadRecord* FindRecord(const FString& UserId);
	const FEasyDDAutoUploadRecord* FindRecord(const FString& UserId) const;
	FEasyDDAutoUploadRecord& FindOrAddRecord(const FString& UserId, const FString& Name);
	/** A new player's record before they change anything (not saved until they do). */
	static FEasyDDAutoUploadRecord MakeDefaultRecord(const FString& UserId);
	/** The protected defaults, built on first use once the game has its recipes (see EasyDD::Items::BuildProtectedDefaults). */
	const TArray<TSubclassOf<UFGItemDescriptor>>& GetProtectedDefaults();
	/** The Never list as it applies now: the defaults without the player's removals, plus their additions. */
	TArray<TSubclassOf<UFGItemDescriptor>> EffectiveNever(const FEasyDDAutoUploadSettings& Settings);
	/** Settings as the client sees and edits them: NeverUpload filled in (EffectiveNever). */
	FEasyDDAutoUploadSettings ForClient(const FEasyDDAutoUploadSettings& Settings);
	/** True if the item stays put in "everything except" mode because of the Never list. Items no recipe makes or uses
	 *  (a mod's loot-only medicine, for example) aren't among the defaults; they are protected by kind unless removed. */
	bool IsNever(const TSet<UClass*>& Never, const TSet<UClass*>& Removed, UClass* ItemClass) const;
	void MarkDirty(const FString& UserId);
	/** This player's "items you already carry" switch; null until their game has sent it. */
	const bool* FindExistingItems(const AFGCharacterPlayer* Character) const;
	/** Keep amounts never exceed what the main inventory holds (they shrink as the player uses the items). */
	static void ClampKeep(FEasyDDAutoUploadRecord& Record, UClass* ItemClass, int32 CountInMain);

	UPROPERTY(SaveGame)
	TArray<FEasyDDAutoUploadRecord> Records;

	UPROPERTY(SaveGame)
	int32 LargestUploadSlotTotal = 0;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UEasyDDAutoUploadListener>> Listeners;

	/** Edits begun but not committed, per user ID. */
	TMap<FString, FEasyDDAutoUploadSettings> Staged;

	TMap<TWeakObjectPtr<AFGCharacterPlayer>, FRuntime> Runtimes;
	/**
	 * The client's "Auto-upload items you already carry" Mod Options switch, per connection; each client sends it. Missing
	 * until then, and nothing moves for that player while it is. Not per user ID: that can arrive or change a little later,
	 * and a value from an earlier visit may be out of date.
	 */
	TMap<TWeakObjectPtr<APlayerController>, bool> ExistingItemsByPlayer;

	/** Built once per world, on first use (again later if the game had no recipes yet). Never saved. */
	UPROPERTY(Transient)
	TArray<TSubclassOf<UFGItemDescriptor>> ProtectedDefaults;
	/** Every item any recipe makes or uses (what the defaults were chosen from). */
	TSet<const UClass*> RecipeItems;
	bool bProtectedDefaultsBuilt = false;
	double LastDefaultsAttempt = -1000.0;
	bool bLastAllowed = true;

	FTimerHandle BindTimer;
	FTimerHandle PassTimer;
	int64 ItemsMoved = 0;
	int64 Passes = 0;
};
