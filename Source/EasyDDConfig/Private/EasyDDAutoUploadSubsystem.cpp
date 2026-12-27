#include "EasyDDAutoUploadSubsystem.h"

#include "EasyDDConfigLog.h"
#include "EasyDDConfigRCO.h"
#include "EasyDDConfigSubsystem.h"
#include "EasyDDInventory.h"
#include "EasyDDItemCategories.h"
#include "EasyDDLayoutGuard.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGCentralStorageSubsystem.h"
#include "FGCharacterPlayer.h"
#include "FGInventoryComponent.h"
#include "FGPlayerController.h"
#include "FGPlayerState.h"
#include "Resources/FGItemDescriptor.h"
#include "Subsystem/SubsystemActorManager.h"
#include "TimerManager.h"

namespace EasyDD::AutoUpload::Detail // named, not anonymous: unity builds merge files
{
	/** How often dirty players get their pass. Short enough to feel instant, long enough to batch a refund's events. */
	constexpr float PassIntervalSeconds = 0.2f;
	/** How often characters are (re)bound: players joining, respawning, leaving. */
	constexpr float BindIntervalSeconds = 1.0f;

	int32 CountInInventory(const UFGInventoryComponent* Inventory, const UClass* ItemClass)
	{
		int32 Total = 0;
		const int32 Slots = EasyDD::Inventory::NumSlots(Inventory);
		for (int32 Slot = 0; Slot < Slots; ++Slot)
		{
			FInventoryStack Stack;
			if (EasyDD::Inventory::GetStack(Inventory, Slot, Stack) && Stack.Item.GetItemClass() == ItemClass)
			{
				Total += Stack.NumItems;
			}
		}
		return Total;
	}

	/** Removes nulls (item classes from a removed mod load as null), non-items and duplicates; caps the length. */
	void SanitizeList(TArray<TSubclassOf<UFGItemDescriptor>>& List)
	{
		TSet<UClass*> Seen;
		TArray<TSubclassOf<UFGItemDescriptor>> Clean;
		for (const TSubclassOf<UFGItemDescriptor>& Item : List)
		{
			UClass* Class = Item.Get();
			if (Class && EasyDD::Items::IsListableItem(Class) && !Seen.Contains(Class) && Clean.Num() < FEasyDDAutoUploadSettings::MaxListEntries)
			{
				Seen.Add(Class);
				Clean.Add(Item);
			}
		}
		List = MoveTemp(Clean);
	}

	FString UserIdOfState(const APlayerState* PlayerState);

	/** The inventory delegates are bound as compiled-in members, and the player state is read inline. Checked once. */
	bool LayoutMatches()
	{
		static const bool bMatches = EasyDD::Inventory::TypesMatch() && EasyDD::Layout::PlayerTypesMatch()
			&& EasyDD::Layout::Matches(UFGInventoryComponent::StaticClass(), sizeof(UFGInventoryComponent),
				{ EASYDD_FIELD(UFGInventoryComponent, OnItemAddedDelegate), EASYDD_FIELD(UFGInventoryComponent, OnItemRemovedDelegate) }, TEXT("Auto-upload"));
		return bMatches;
	}

	UEasyDDConfigRCO* RcoOf(AFGPlayerController* PlayerController)
	{
		// The exported (non-template) lookup; the template one is inline and reads a compiled offset.
		return PlayerController ? Cast<UEasyDDConfigRCO>(PlayerController->GetRemoteCallObjectOfClass(UEasyDDConfigRCO::StaticClass())) : nullptr;
	}
}

// ------------------------------------------------------------------ listener

void UEasyDDAutoUploadListener::Bind()
{
	if (UFGInventoryComponent* Inventory = Main.Get())
	{
		Inventory->OnItemAddedDelegate.AddUniqueDynamic(this, &UEasyDDAutoUploadListener::OnMainAdded);
		Inventory->OnItemRemovedDelegate.AddUniqueDynamic(this, &UEasyDDAutoUploadListener::OnMainRemoved);
	}
	if (UFGInventoryComponent* Inventory = Upload.Get())
	{
		Inventory->OnItemRemovedDelegate.AddUniqueDynamic(this, &UEasyDDAutoUploadListener::OnUploadRemoved);
	}
}

void UEasyDDAutoUploadListener::Unbind()
{
	if (UFGInventoryComponent* Inventory = Main.Get())
	{
		Inventory->OnItemAddedDelegate.RemoveDynamic(this, &UEasyDDAutoUploadListener::OnMainAdded);
		Inventory->OnItemRemovedDelegate.RemoveDynamic(this, &UEasyDDAutoUploadListener::OnMainRemoved);
	}
	if (UFGInventoryComponent* Inventory = Upload.Get())
	{
		Inventory->OnItemRemovedDelegate.RemoveDynamic(this, &UEasyDDAutoUploadListener::OnUploadRemoved);
	}
}

void UEasyDDAutoUploadListener::OnMainAdded(TSubclassOf<UFGItemDescriptor> ItemClass, const int32 NumAdded, UFGInventoryComponent* SourceInventory)
{
	if (SourceInventory && SourceInventory == Main.Get())
	{
		return; // rearranged within the inventory: nothing new arrived
	}
	if (AEasyDDAutoUploadSubsystem* Subsystem = Owner.Get())
	{
		// Only a drag out of an upload slot reports a reliable source (0.4.0 spike, S3).
		Subsystem->NotifyMainAdded(Character.Get(), ItemClass.Get(), NumAdded, SourceInventory != nullptr && SourceInventory == Upload.Get());
	}
}

void UEasyDDAutoUploadListener::OnMainRemoved(TSubclassOf<UFGItemDescriptor> ItemClass, int32, UFGInventoryComponent*)
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = Owner.Get())
	{
		Subsystem->NotifyMainRemoved(Character.Get(), ItemClass.Get());
	}
}

void UEasyDDAutoUploadListener::OnUploadRemoved(TSubclassOf<UFGItemDescriptor>, int32, UFGInventoryComponent*)
{
	if (AEasyDDAutoUploadSubsystem* Subsystem = Owner.Get())
	{
		Subsystem->NotifyUploadRemoved(Character.Get());
	}
}

// ------------------------------------------------------------------ subsystem

AEasyDDAutoUploadSubsystem::AEasyDDAutoUploadSubsystem()
{
	ReplicationPolicy = ESubsystemReplicationPolicy::SpawnOnServer;
	PrimaryActorTick.bCanEverTick = false;
}

AEasyDDAutoUploadSubsystem* AEasyDDAutoUploadSubsystem::Get(UWorld* World)
{
	USubsystemActorManager* Manager = World ? World->GetSubsystem<USubsystemActorManager>() : nullptr;
	return Manager ? Manager->GetSubsystemActor<AEasyDDAutoUploadSubsystem>() : nullptr;
}

void AEasyDDAutoUploadSubsystem::PostLoadGame_Implementation(int32, int32)
{
	// Items from a mod that was removed load as null; empty records stay (the player's on/off and mode still count).
	for (FEasyDDAutoUploadRecord& Record : Records)
	{
		EasyDD::AutoUpload::Detail::SanitizeList(Record.Settings.AutoUpload);
		EasyDD::AutoUpload::Detail::SanitizeList(Record.Settings.NeverAdded);
		EasyDD::AutoUpload::Detail::SanitizeList(Record.Settings.NeverRemoved);
		Record.Settings.NeverUpload.Reset(); // never saved; worked out when needed
		Record.Settings.NeverDefaults.Reset();
		Record.Keep.RemoveAll([](const FEasyDDKeepAmount& Keep) { return !Keep.Item || Keep.Amount <= 0; });
	}
	Records.RemoveAll([](const FEasyDDAutoUploadRecord& Record) { return Record.UserId.IsEmpty(); });
	UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload: loaded %d player record(s) from the save"), Records.Num());
}

void AEasyDDAutoUploadSubsystem::BeginPlay()
{
	Super::BeginPlay();
	if (!HasAuthority())
	{
		return;
	}
	if (!EasyDD::AutoUpload::Detail::LayoutMatches())
	{
		return; // logged which type differs; the saved lists are kept
	}
	FTimerManager& Timers = GetWorldTimerManager();
	Timers.SetTimer(BindTimer, this, &AEasyDDAutoUploadSubsystem::OnBindScan, EasyDD::AutoUpload::Detail::BindIntervalSeconds, true, 0.5f);
	Timers.SetTimer(PassTimer, this, &AEasyDDAutoUploadSubsystem::OnPassTimer, EasyDD::AutoUpload::Detail::PassIntervalSeconds, true);
}

void AEasyDDAutoUploadSubsystem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}
	for (UEasyDDAutoUploadListener* Listener : Listeners)
	{
		if (Listener)
		{
			Listener->Unbind();
		}
	}
	Listeners.Reset();
	Runtimes.Reset();
	Super::EndPlay(EndPlayReason);
}

bool AEasyDDAutoUploadSubsystem::IsHostAllowing() const
{
	return AEasyDDConfigSubsystem::ReadAllowAutoUpload(GetWorld());
}

FString AEasyDDAutoUploadSubsystem::UserIdOf(const AFGCharacterPlayer* Character) const
{
	return EasyDD::AutoUpload::Detail::UserIdOfState(Character ? Character->GetPlayerState() : nullptr);
}

#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
/** Tests only (EasyDD.Dev.SeparatePlayers): two games on one PC share one account, so one ID; this keeps them apart. */
bool GEasyDDDevSeparatePlayers = false;
#endif

FString EasyDD::AutoUpload::Detail::UserIdOfState(const APlayerState* PlayerState)
{
	const AFGPlayerState* State = Cast<AFGPlayerState>(PlayerState);
	if (!State)
	{
		return FString(); // offline character: nobody to upload for
	}
	// Never AFGPlayerState::GetUserID(): it asserts and crashes the game in single player (0.4.0-dev.4 and dev.5 layout runs),
	// even when the net ID below is valid. The engine's own ToString() (CoreOnline, exported) handles every kind of ID.
	const FUniqueNetIdRepl NetId = State->GetUniqueNetId();
	FString Id = NetId.IsValid() ? NetId.ToString() : FString();
	if (Id.IsEmpty())
	{
		// No online ID (offline play): fall back to the name, which is stable for the same account.
		Id = TEXT("name:") + State->GetPlayerName();
	}
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	const APlayerController* Controller = GEasyDDDevSeparatePlayers ? State->GetPlayerController() : nullptr;
	if (Controller && !Controller->IsLocalController())
	{
		Id += TEXT("#joined");
	}
#endif
	return Id;
}

FString AEasyDDAutoUploadSubsystem::UserIdOf(const AFGPlayerController* PlayerController) const
{
	// From the player state, not the pawn: a player who is dead (no pawn) can still change their settings.
	return EasyDD::AutoUpload::Detail::UserIdOfState(PlayerController ? PlayerController->PlayerState.Get() : nullptr);
}

FEasyDDAutoUploadRecord* AEasyDDAutoUploadSubsystem::FindRecord(const FString& UserId)
{
	return Records.FindByPredicate([&](const FEasyDDAutoUploadRecord& Record) { return Record.UserId == UserId; });
}

const FEasyDDAutoUploadRecord* AEasyDDAutoUploadSubsystem::FindRecord(const FString& UserId) const
{
	return Records.FindByPredicate([&](const FEasyDDAutoUploadRecord& Record) { return Record.UserId == UserId; });
}

FEasyDDAutoUploadRecord AEasyDDAutoUploadSubsystem::MakeDefaultRecord(const FString& UserId)
{
	FEasyDDAutoUploadRecord Record;
	Record.UserId = UserId;
	return Record; // no Never changes: the defaults apply as they are
}

const TArray<TSubclassOf<UFGItemDescriptor>>& AEasyDDAutoUploadSubsystem::GetProtectedDefaults()
{
	const double Now = FPlatformTime::Seconds();
	if (!bProtectedDefaultsBuilt && Now - LastDefaultsAttempt >= 5.0) // not on every pass while the game has no recipes yet (each try logs)
	{
		LastDefaultsAttempt = Now;
		EasyDD::Items::FProtectedDefaults Built = EasyDD::Items::BuildProtectedDefaults(GetWorld());
		if (Built.bComplete)
		{
			ProtectedDefaults = MoveTemp(Built.Items);
			RecipeItems = MoveTemp(Built.Known);
			bProtectedDefaultsBuilt = true;
		}
	}
	return ProtectedDefaults;
}

TArray<TSubclassOf<UFGItemDescriptor>> AEasyDDAutoUploadSubsystem::EffectiveNever(const FEasyDDAutoUploadSettings& Settings)
{
	const TSet<TSubclassOf<UFGItemDescriptor>> Removed(Settings.NeverRemoved);
	TArray<TSubclassOf<UFGItemDescriptor>> Out;
	for (const TSubclassOf<UFGItemDescriptor>& Item : GetProtectedDefaults())
	{
		if (!Removed.Contains(Item))
		{
			Out.Add(Item);
		}
	}
	for (const TSubclassOf<UFGItemDescriptor>& Item : Settings.NeverAdded)
	{
		if (Out.Num() < FEasyDDAutoUploadSettings::MaxListEntries)
		{
			Out.AddUnique(Item);
		}
	}
	return Out;
}

FEasyDDAutoUploadSettings AEasyDDAutoUploadSubsystem::ForClient(const FEasyDDAutoUploadSettings& Settings)
{
	FEasyDDAutoUploadSettings Out = Settings;
	Out.NeverUpload = EffectiveNever(Settings);
	Out.NeverDefaults = GetProtectedDefaults();
	return Out;
}

bool AEasyDDAutoUploadSubsystem::IsNever(const TSet<UClass*>& Never, const TSet<UClass*>& Removed, UClass* ItemClass) const
{
	if (Never.Contains(ItemClass))
	{
		return true;
	}
	if (!bProtectedDefaultsBuilt || RecipeItems.Contains(ItemClass))
	{
		return false; // a known item that isn't on the list
	}
	// No recipe makes or uses it, so the defaults couldn't include it: protect it by kind, as they would have.
	return EasyDD::Items::IsProtectedKind(ItemClass) && !Removed.Contains(ItemClass);
}

FEasyDDAutoUploadRecord& AEasyDDAutoUploadSubsystem::FindOrAddRecord(const FString& UserId, const FString& Name)
{
	if (FEasyDDAutoUploadRecord* Existing = FindRecord(UserId))
	{
		Existing->LastKnownName = Name;
		return *Existing;
	}
	FEasyDDAutoUploadRecord& Added = Records.Add_GetRef(MakeDefaultRecord(UserId));
	Added.LastKnownName = Name;
	return Added;
}

void AEasyDDAutoUploadSubsystem::MarkDirty(const FString& UserId)
{
	for (TPair<TWeakObjectPtr<AFGCharacterPlayer>, FRuntime>& Pair : Runtimes)
	{
		if (Pair.Value.UserId == UserId)
		{
			Pair.Value.bDirty = true;
		}
	}
}

void AEasyDDAutoUploadSubsystem::ClampKeep(FEasyDDAutoUploadRecord& Record, UClass* ItemClass, const int32 CountInMain)
{
	for (int32 Index = Record.Keep.Num() - 1; Index >= 0; --Index)
	{
		FEasyDDKeepAmount& Keep = Record.Keep[Index];
		if (Keep.Item.Get() == ItemClass)
		{
			Keep.Amount = FMath::Min(Keep.Amount, CountInMain);
			if (Keep.Amount <= 0)
			{
				Record.Keep.RemoveAt(Index);
			}
		}
	}
}

// ------------------------------------------------------------------ requests

void AEasyDDAutoUploadSubsystem::BeginEdit(AFGPlayerController* Sender)
{
	const FString UserId = UserIdOf(Sender);
	if (UserId.IsEmpty())
	{
		return;
	}
	const FEasyDDAutoUploadRecord* Record = FindRecord(UserId);
	// Edits are made to the list as the client sees it; CommitEdit turns it back into the player's changes.
	Staged.Add(UserId, ForClient(Record ? Record->Settings : MakeDefaultRecord(UserId).Settings));
}

void AEasyDDAutoUploadSubsystem::StageChange(AFGPlayerController* Sender, const EEasyDDAutoUploadList List, const bool bAdd, const TArray<TSubclassOf<UFGItemDescriptor>>& Items)
{
	FEasyDDAutoUploadSettings* Edit = Staged.Find(UserIdOf(Sender));
	if (!Edit || (List != EEasyDDAutoUploadList::Auto && List != EEasyDDAutoUploadList::Never))
	{
		return;
	}
	TArray<TSubclassOf<UFGItemDescriptor>>& Target = Edit->List(List);
	for (const TSubclassOf<UFGItemDescriptor>& Item : Items)
	{
		if (!bAdd)
		{
			Target.Remove(Item);
		}
		else if (Target.Num() < FEasyDDAutoUploadSettings::MaxListEntries && EasyDD::Items::IsListableItem(Item.Get()))
		{
			Target.AddUnique(Item);
		}
		else
		{
			UE_LOG(LogEasyDDConfig, Warning, TEXT("Auto-upload: ignored a list entry from a client (%s)"), Item ? *Item->GetName() : TEXT("not an item this server knows"));
		}
	}
}

void AEasyDDAutoUploadSubsystem::CommitEdit(AFGPlayerController* Sender, const bool bEnabled, const EEasyDDAutoUploadMode Mode)
{
	const FString UserId = UserIdOf(Sender);
	FEasyDDAutoUploadSettings Edit;
	if (UserId.IsEmpty() || !Staged.RemoveAndCopyValue(UserId, Edit))
	{
		return;
	}
	Edit.bEnabled = bEnabled;
	Edit.Mode = Mode == EEasyDDAutoUploadMode::AllExceptProtected ? Mode : EEasyDDAutoUploadMode::OnlyListed; // any other value from a client is the safe mode
	// Only the player's changes to the defaults are kept (see FEasyDDAutoUploadSettings::NeverUpload).
	const int32 NeverCount = Edit.NeverUpload.Num();
	const TSet<TSubclassOf<UFGItemDescriptor>> Never(Edit.NeverUpload);
	// The defaults as they were when the edit began. If they were only built since then, comparing with the new list would
	// read every default as "removed by the player" and leave all equipment unprotected.
	const TArray<TSubclassOf<UFGItemDescriptor>> Defaults = MoveTemp(Edit.NeverDefaults);
	const TSet<TSubclassOf<UFGItemDescriptor>> DefaultSet(Defaults);
	Edit.NeverAdded.Reset();
	if (Defaults.Num() > 0) // without defaults nothing is known about removals: keep the saved ones
	{
		Edit.NeverRemoved.Reset();
	}
	for (const TSubclassOf<UFGItemDescriptor>& Item : Edit.NeverUpload)
	{
		if (!DefaultSet.Contains(Item))
		{
			Edit.NeverAdded.Add(Item);
		}
	}
	for (const TSubclassOf<UFGItemDescriptor>& Item : Defaults)
	{
		if (!Never.Contains(Item))
		{
			Edit.NeverRemoved.Add(Item);
		}
	}
	Edit.NeverUpload.Reset();
	Edit.NeverDefaults.Reset();
	const FString Name = Sender->PlayerState ? Sender->PlayerState->GetPlayerName() : FString();
	FEasyDDAutoUploadRecord& Record = FindOrAddRecord(UserId, Name);
	Record.Settings = MoveTemp(Edit);
	UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload: %s set it %s, %s, %d listed, %d never (the %d defaults, %d added, %d removed)"), *Name,
		Record.Settings.bEnabled ? TEXT("on") : TEXT("off"),
		Record.Settings.Mode == EEasyDDAutoUploadMode::OnlyListed ? TEXT("only listed items") : TEXT("everything except protected"),
		Record.Settings.AutoUpload.Num(), NeverCount, Defaults.Num(), Record.Settings.NeverAdded.Num(), Record.Settings.NeverRemoved.Num());
	MarkDirty(UserId);
	SendStateTo(Sender);
}

void AEasyDDAutoUploadSubsystem::SetPlayerExistingItems(AFGPlayerController* Sender, const bool bExistingItems)
{
	if (!Sender)
	{
		return;
	}
	const TWeakObjectPtr<APlayerController> Key(Sender);
	const bool* Before = ExistingItemsByPlayer.Find(Key);
	const bool bChanged = Before ? *Before != bExistingItems : !bExistingItems; // "on" is the default: not worth a line per join
	ExistingItemsByPlayer.Add(Key, bExistingItems);
	if (bChanged)
	{
		UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload: %s moves %s"), Sender->PlayerState ? *Sender->PlayerState->GetPlayerName() : TEXT("?"),
			bExistingItems ? TEXT("listed items whenever an upload slot is free") : TEXT("only items as they arrive"));
	}
	MarkDirty(UserIdOf(Sender));
}

const bool* AEasyDDAutoUploadSubsystem::FindExistingItems(const AFGCharacterPlayer* Character) const
{
	const APlayerState* State = Character ? Character->GetPlayerState() : nullptr;
	return State ? ExistingItemsByPlayer.Find(TWeakObjectPtr<APlayerController>(State->GetPlayerController())) : nullptr;
}

void AEasyDDAutoUploadSubsystem::ClearKeepAmounts(AFGPlayerController* Sender)
{
	if (FEasyDDAutoUploadRecord* Record = FindRecord(UserIdOf(Sender)))
	{
		Record->Keep.Reset();
		MarkDirty(Record->UserId);
	}
	SendStateTo(Sender);
}

void AEasyDDAutoUploadSubsystem::SendStateTo(AFGPlayerController* PlayerController)
{
	UEasyDDConfigRCO* Rco = EasyDD::AutoUpload::Detail::RcoOf(PlayerController);
	const FString UserId = UserIdOf(PlayerController);
	if (!Rco || UserId.IsEmpty())
	{
		return;
	}
	const FEasyDDAutoUploadRecord* Record = FindRecord(UserId);
	const FEasyDDAutoUploadRecord Shown = Record ? *Record : MakeDefaultRecord(UserId);
	Rco->SendAutoUploadStateToClient(ForClient(Shown.Settings), Shown.Keep);
}

// ------------------------------------------------------------------ events

void AEasyDDAutoUploadSubsystem::NotifyMainAdded(AFGCharacterPlayer* Character, UClass* ItemClass, const int32 NumAdded, const bool bFromUploadSlot)
{
	FRuntime* Runtime = Runtimes.Find(TWeakObjectPtr<AFGCharacterPlayer>(Character));
	if (!Runtime || !ItemClass || NumAdded <= 0)
	{
		return;
	}
	if (bFromUploadSlot)
	{
		// The player took items back out of an upload slot: keep that many, or they would be put straight back. Not while
		// auto-upload is off, or turning it on later would leave items behind for no visible reason.
		if (FEasyDDAutoUploadRecord* Record = FindRecord(Runtime->UserId); Record && Record->Settings.bEnabled)
		{
			FEasyDDKeepAmount* Keep = Record->Keep.FindByPredicate([&](const FEasyDDKeepAmount& Entry) { return Entry.Item.Get() == ItemClass; });
			if (!Keep && Record->Keep.Num() < FEasyDDAutoUploadSettings::MaxListEntries)
			{
				Keep = &Record->Keep.AddDefaulted_GetRef();
				Keep->Item = ItemClass;
			}
			if (Keep)
			{
				Keep->Amount = static_cast<int32>(FMath::Min<int64>(static_cast<int64>(Keep->Amount) + NumAdded, MAX_int32));
			}
		}
		return;
	}
	Runtime->Arrivals.FindOrAdd(TWeakObjectPtr<UClass>(ItemClass)) += NumAdded;
	Runtime->bDirty = true;
}

void AEasyDDAutoUploadSubsystem::NotifyMainRemoved(AFGCharacterPlayer* Character, UClass* ItemClass)
{
	// Not checked right here: moving a stack within the inventory is a remove and an add, and in between the count looks
	// as if the items were used. By the next pass timer only real changes are left.
	FRuntime* Runtime = Runtimes.Find(TWeakObjectPtr<AFGCharacterPlayer>(Character));
	if (Runtime && ItemClass)
	{
		Runtime->ClampPending.Add(TWeakObjectPtr<UClass>(ItemClass));
	}
}

void AEasyDDAutoUploadSubsystem::NotifyUploadRemoved(AFGCharacterPlayer* Character)
{
	if (FRuntime* Runtime = Runtimes.Find(TWeakObjectPtr<AFGCharacterPlayer>(Character)))
	{
		// A slot came free (an item uploaded, or the player took one out); only the "whenever there's room" timing uses it.
		const bool* Existing = FindExistingItems(Character);
		if (!Existing || *Existing)
		{
			Runtime->bDirty = true;
		}
	}
}

// ------------------------------------------------------------------ timers

void AEasyDDAutoUploadSubsystem::OnBindScan()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	for (auto It = ExistingItemsByPlayer.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent(); // left the game; sent again on the next join
		}
	}
	// Drop characters that are gone or have no player right now (driving a vehicle counts; they are bound again afterwards).
	for (auto It = Runtimes.CreateIterator(); It; ++It)
	{
		const FString Id = UserIdOf(It.Key().Get());
		if (Id.IsEmpty())
		{
			It.RemoveCurrent();
		}
		else if (It.Value().UserId != Id)
		{
			It.Value().UserId = Id; // the online ID can arrive a little after the character
			It.Value().bDirty = true;
		}
	}
	for (int32 Index = Listeners.Num() - 1; Index >= 0; --Index)
	{
		UEasyDDAutoUploadListener* Listener = Listeners[Index];
		if (!Listener || !Listener->Character.IsValid() || !Runtimes.Contains(Listener->Character))
		{
			if (Listener)
			{
				Listener->Unbind();
			}
			Listeners.RemoveAt(Index);
		}
	}
	// Bind new ones.
	for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
	{
		AFGCharacterPlayer* Character = *It;
		if (!Character->HasActorBegunPlay() || Character->IsActorBeingDestroyed() || Runtimes.Contains(TWeakObjectPtr<AFGCharacterPlayer>(Character)))
		{
			continue;
		}
		const FString UserId = UserIdOf(Character);
		UFGInventoryComponent* Main = EasyDD::Inventory::PlayerMain(Character);
		UFGInventoryComponent* Upload = EasyDD::Inventory::PlayerUpload(Character);
		if (UserId.IsEmpty() || !Main || !Upload)
		{
			continue;
		}
		UEasyDDAutoUploadListener* Listener = NewObject<UEasyDDAutoUploadListener>(this);
		Listener->Owner = this;
		Listener->Character = Character;
		Listener->Main = Main;
		Listener->Upload = Upload;
		Listener->Bind();
		Listeners.Add(Listener);
		FRuntime& Runtime = Runtimes.Add(TWeakObjectPtr<AFGCharacterPlayer>(Character));
		Runtime.UserId = UserId;
		Runtime.bDirty = true;
	}
	// The player's state is not pushed here: the client asks for it when it needs it, so joining gets no extra traffic.
}

void AEasyDDAutoUploadSubsystem::OnPassTimer()
{
	const bool bAllowed = IsHostAllowing();
	const bool bJustAllowed = bAllowed && !bLastAllowed;
	bLastAllowed = bAllowed;
	for (TPair<TWeakObjectPtr<AFGCharacterPlayer>, FRuntime>& Pair : Runtimes)
	{
		FRuntime& Runtime = Pair.Value;
		if (Runtime.ClampPending.Num() > 0)
		{
			FEasyDDAutoUploadRecord* Record = Pair.Key.IsValid() ? FindRecord(Runtime.UserId) : nullptr;
			if (Record && Record->Keep.Num() > 0)
			{
				const UFGInventoryComponent* Main = EasyDD::Inventory::PlayerMain(Pair.Key.Get());
				for (const TWeakObjectPtr<UClass>& ItemClass : Runtime.ClampPending)
				{
					ClampKeep(*Record, ItemClass.Get(), EasyDD::AutoUpload::Detail::CountInInventory(Main, ItemClass.Get()));
				}
			}
			Runtime.ClampPending.Reset();
		}
		Runtime.bDirty |= bJustAllowed;
		if (!Runtime.bDirty)
		{
			continue;
		}
		// The player's game sends its "items you already carry" switch about a second after the world is ready. Until then
		// nothing moves (arrivals are remembered): with the switch off, a first pass would upload what they carry.
		if (bAllowed && Pair.Key.IsValid() && !FindExistingItems(Pair.Key.Get()))
		{
			continue;
		}
		Runtime.bDirty = false;
		if (bAllowed && Pair.Key.IsValid())
		{
			RunPass(Pair.Key.Get(), Runtime);
		}
		Runtime.Arrivals.Reset(); // "only items as they arrive": what couldn't move right now stays in the inventory
	}
}

void AEasyDDAutoUploadSubsystem::RunPass(AFGCharacterPlayer* Character, FRuntime& Runtime)
{
	FEasyDDAutoUploadRecord* Record = FindRecord(Runtime.UserId);
	if (!Record || !Record->Settings.bEnabled)
	{
		return;
	}
	UFGInventoryComponent* Main = EasyDD::Inventory::PlayerMain(Character);
	UFGInventoryComponent* Upload = EasyDD::Inventory::PlayerUpload(Character);
	const AFGCentralStorageSubsystem* Depot = AFGCentralStorageSubsystem::Get(GetWorld());
	if (!Main || !Upload || !Depot)
	{
		return;
	}
	const bool* ExistingSetting = FindExistingItems(Character);
	if (!ExistingSetting)
	{
		return; // OnPassTimer waits for it
	}
	const bool bExistingItems = *ExistingSetting;
	if (!bExistingItems && Runtime.Arrivals.Num() == 0)
	{
		return;
	}
	const FEasyDDAutoUploadSettings& Settings = Record->Settings;
	const bool bOnlyListed = Settings.Mode == EEasyDDAutoUploadMode::OnlyListed;
	TSet<UClass*> Listed;
	TSet<UClass*> Removed;
	if (bOnlyListed)
	{
		for (const TSubclassOf<UFGItemDescriptor>& Item : Settings.AutoUpload)
		{
			Listed.Add(Item.Get());
		}
		if (Listed.Num() == 0)
		{
			return;
		}
	}
	else
	{
		if (!bProtectedDefaultsBuilt && GetProtectedDefaults().Num() == 0)
		{
			return; // the game has no recipes yet, so nothing is known to be safe to move; tried again on the next pass
		}
		for (const TSubclassOf<UFGItemDescriptor>& Item : EffectiveNever(Settings))
		{
			Listed.Add(Item.Get());
		}
		for (const TSubclassOf<UFGItemDescriptor>& Item : Settings.NeverRemoved)
		{
			Removed.Add(Item.Get());
		}
	}

	// Counts per item class: in the main inventory, and already queued in the upload slots.
	TMap<UClass*, int32> InMain;
	TMap<UClass*, int32> Queued;
	const int32 MainSlots = EasyDD::Inventory::NumSlots(Main);
	const int32 UploadSlots = EasyDD::Inventory::NumSlots(Upload);
	for (int32 Slot = 0; Slot < MainSlots; ++Slot)
	{
		FInventoryStack Stack;
		if (EasyDD::Inventory::GetStack(Main, Slot, Stack))
		{
			InMain.FindOrAdd(Stack.Item.GetItemClass()) += Stack.NumItems;
		}
	}
	for (int32 Slot = 0; Slot < UploadSlots; ++Slot)
	{
		FInventoryStack Stack;
		if (EasyDD::Inventory::GetStack(Upload, Slot, Stack))
		{
			Queued.FindOrAdd(Stack.Item.GetItemClass()) += Stack.NumItems;
		}
	}

	// How many of each class may move this pass: above the keep amount, within the depot's free room (counting what is
	// already queued, so a full depot never clogs the slots), and in "only new items" timing, no more than just arrived.
	TMap<UClass*, int32> Budget;
	auto BudgetFor = [&](UClass* ItemClass) -> int32&
	{
		if (int32* Existing = Budget.Find(ItemClass))
		{
			return *Existing;
		}
		const int32 Have = InMain.FindRef(ItemClass);
		ClampKeep(*Record, ItemClass, Have);
		const FEasyDDKeepAmount* Keep = Record->Keep.FindByPredicate([&](const FEasyDDKeepAmount& Entry) { return Entry.Item.Get() == ItemClass; });
		int64 Allowed = Have - (Keep ? Keep->Amount : 0);
		const int64 Room = static_cast<int64>(Depot->GetCentralStorageItemLimit(ItemClass)) - Depot->GetNumItemsFromCentralStorage(ItemClass) - Queued.FindRef(ItemClass);
		Allowed = FMath::Min(Allowed, Room);
		if (!bExistingItems)
		{
			Allowed = FMath::Min<int64>(Allowed, Runtime.Arrivals.FindRef(TWeakObjectPtr<UClass>(ItemClass)));
		}
		return Budget.Add(ItemClass, static_cast<int32>(FMath::Clamp<int64>(Allowed, 0, MAX_int32)));
	};

	int32 MovedThisPass = 0;
	for (int32 Slot = MainSlots - 1; Slot >= 0; --Slot) // from the back: the front slots are the ones players arrange by hand
	{
		FInventoryStack Stack;
		if (!EasyDD::Inventory::GetStack(Main, Slot, Stack))
		{
			continue;
		}
		UClass* ItemClass = Stack.Item.GetItemClass();
		const bool bEligible = bOnlyListed
			? Listed.Contains(ItemClass)
			: !IsNever(Listed, Removed, ItemClass) && !EasyDD::Items::IsAlwaysProtected(Stack);
		if (!bEligible || !Depot->CanUploadInventoryItemToCentralStorage(Stack.Item))
		{
			continue;
		}
		int32& Left = BudgetFor(ItemClass);
		if (Left <= 0)
		{
			continue;
		}
		FInventoryStack Part = Stack;
		Part.NumItems = FMath::Min(Stack.NumItems, Left);
		const int32 Added = Upload->AddStack(Part, /*allowPartialAdd=*/true);
		if (Added > 0)
		{
			Main->RemoveFromIndex(Slot, Added); // added first, removed second: a failed add can't lose anything
			Left -= Added;
			MovedThisPass += Added;
		}
	}
	++Passes;
	ItemsMoved += MovedThisPass;
	UE_LOG(LogEasyDDConfig, VeryVerbose, TEXT("Auto-upload pass for %s: moved %d"), *Record->LastKnownName, MovedThisPass);
}

void AEasyDDAutoUploadSubsystem::DescribeStatus(TArray<FString>& OutLines) const
{
	OutLines.Add(FString::Printf(TEXT("  Auto-upload: %s by the host; %d player record(s) in this save; %lld item(s) moved in %lld pass(es) this session"),
		IsHostAllowing() ? TEXT("allowed") : TEXT("turned off"), Records.Num(), ItemsMoved, Passes));
	for (const FEasyDDAutoUploadRecord& Record : Records)
	{
		const bool* Existing = nullptr;
		for (const TPair<TWeakObjectPtr<AFGCharacterPlayer>, FRuntime>& Pair : Runtimes)
		{
			if (Pair.Value.UserId == Record.UserId)
			{
				Existing = FindExistingItems(Pair.Key.Get());
			}
		}
		OutLines.Add(FString::Printf(TEXT("    %s: %s, %s, %d listed, never list = the %d defaults +%d -%d, %d keep amount(s)%s"),
			Record.LastKnownName.IsEmpty() ? TEXT("(unnamed)") : *Record.LastKnownName, Record.Settings.bEnabled ? TEXT("on") : TEXT("off"),
			Record.Settings.Mode == EEasyDDAutoUploadMode::OnlyListed ? TEXT("only listed") : TEXT("everything except protected"),
			Record.Settings.AutoUpload.Num(), ProtectedDefaults.Num(), Record.Settings.NeverAdded.Num(), Record.Settings.NeverRemoved.Num(), Record.Keep.Num(),
			Existing && !*Existing ? TEXT(", new items only") : TEXT("")));
	}
}
