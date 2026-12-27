// 0.4.0 spike: development console commands (EasyDD.Dev.*), compiled only when EASYDD_DEV_SPIKE=1. See EasyDDDevSpike.h.

#include "EasyDDDevSpike.h"

#include "EasyDDAutoUploadSubsystem.h"
#include "EasyDDAutoUploadUI.h"
#include "EasyDDConfigLog.h"
#include "FGPlayerController.h"

#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/PanelSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/UniformGridPanel.h"
#include "Components/UniformGridSlot.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "InputActionValue.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/EditableTextBox.h"
#include "Components/Image.h"
#include "Components/PanelWidget.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGCentralStorageSubsystem.h"
#include "FGCharacterPlayer.h"
#include "FGInventoryComponent.h"
#include "FGPlayerSettings.h"
#include "FGUnlockSubsystem.h"
#include "Equipment/FGAmmoType.h"
#include "Equipment/FGEquipment.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "Resources/FGConsumableDescriptor.h"
#include "Resources/FGEquipmentDescriptor.h"
#include "Resources/FGItemDescriptor.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

// ------------------------------------------------------------------ widgets (always compiled; only the commands create them)

FString UEasyDDSpikeListener::Describe(const UFGInventoryComponent* Other) const
{
	if (!Other)
	{
		return TEXT("null");
	}
	if (Other == PlayerUpload.Get())
	{
		return TEXT("this player's UPLOAD inventory");
	}
	if (Other == PlayerMain.Get())
	{
		return TEXT("this player's MAIN inventory");
	}
	const AActor* Owner = Other->GetOwner();
	return FString::Printf(TEXT("%s on %s (%s)"), *Other->GetName(), Owner ? *Owner->GetName() : TEXT("no owner"), Owner ? *Owner->GetClass()->GetName() : TEXT("-"));
}

void UEasyDDSpikeListener::OnAdded(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumAdded, UFGInventoryComponent* SourceInventory)
{
	const AActor* Owner = Watched.IsValid() ? Watched->GetOwner() : nullptr;
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE ADD    %s %s: +%d %s, source %s (net mode %d, frame %llu)"), *PlayerName, *InventoryLabel, NumAdded,
		ItemClass ? *ItemClass->GetName() : TEXT("null"), *Describe(SourceInventory), Owner ? static_cast<int32>(Owner->GetNetMode()) : -1, GFrameCounter);
}

void UEasyDDSpikeListener::OnRemoved(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumRemoved, UFGInventoryComponent* TargetInventory)
{
	const AActor* Owner = Watched.IsValid() ? Watched->GetOwner() : nullptr;
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE REMOVE %s %s: -%d %s, target %s (net mode %d, frame %llu)"), *PlayerName, *InventoryLabel, NumRemoved,
		ItemClass ? *ItemClass->GetName() : TEXT("null"), *Describe(TargetInventory), Owner ? static_cast<int32>(Owner->GetNetMode()) : -1, GFrameCounter);
}

bool UEasyDDSpikeModal::Initialize()
{
	const bool bResult = Super::Initialize();
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		UBorder* Backdrop = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Backdrop"));
		Backdrop->SetBrushColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.6f));
		Backdrop->SetHorizontalAlignment(HAlign_Center);
		Backdrop->SetVerticalAlignment(VAlign_Center);
		UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Panel"));
		Panel->SetBrushColor(FLinearColor(0.05f, 0.05f, 0.08f, 0.95f));
		Panel->SetPadding(FMargin(24.0f));
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("Box"));
		UTextBlock* Text = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Text"));
		Text->SetText(FText::FromString(TEXT("Easy DD Config spike window.\nType in the box, then press Esc: only this window should close.")));
		UEditableTextBox* Edit = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(), TEXT("Search"));
		Edit->SetHintText(FText::FromString(TEXT("Search items...")));
		Box->AddChildToVerticalBox(Text);
		Box->AddChildToVerticalBox(Edit);
		Panel->SetContent(Box);
		Backdrop->SetContent(Panel);
		WidgetTree->RootWidget = Backdrop;
		SetIsFocusable(true);
	}
	return bResult;
}

FReply UEasyDDSpikeModal::NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE MODAL preview key %s"), *InKeyEvent.GetKey().ToString());
	if (InKeyEvent.GetKey() == EKeys::Escape || InKeyEvent.GetKey() == EKeys::Gamepad_FaceButton_Right)
	{
		UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE MODAL closing on %s"), *InKeyEvent.GetKey().ToString());
		RemoveFromParent();
		return FReply::Handled();
	}
	return Super::NativeOnPreviewKeyDown(InGeometry, InKeyEvent);
}

FReply UEasyDDSpikeModal::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE MODAL key %s"), *InKeyEvent.GetKey().ToString());
	return FReply::Handled(); // keep keys from reaching the inventory screen behind the window
}

bool UEasyDDSpikeButton::Initialize()
{
	const bool bResult = Super::Initialize();
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("SpikeButton"));
		UTextBlock* Text = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SpikeText"));
		Text->SetText(FText::FromString(TEXT("Auto-upload (spike)")));
		Button->AddChild(Text);
		Button->OnClicked.AddDynamic(this, &UEasyDDSpikeButton::OnClicked);
		WidgetTree->RootWidget = Button;
	}
	return bResult;
}

void UEasyDDSpikeButton::OnClicked()
{
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE BUTTON clicked; opening the spike window"));
	if (UEasyDDSpikeModal* Modal = CreateWidget<UEasyDDSpikeModal>(GetOwningPlayer(), UEasyDDSpikeModal::StaticClass()))
	{
		Modal->AddToViewport(1000);
		Modal->SetUserFocus(GetOwningPlayer());
		Modal->SetKeyboardFocus();
	}
}

#if EASYDD_DEV_SPIKE

/** Defined next to UserIdOfState (EasyDDAutoUploadSubsystem.cpp). */
extern bool GEasyDDDevSeparatePlayers;

// ------------------------------------------------------------------ helpers
namespace
{
	/** Reads an object-typed UPROPERTY by name through reflection (no compiled offset). */
	template <class T>
	T* GetObjectProperty(const UObject* Object, const TCHAR* Name)
	{
		if (!Object)
		{
			return nullptr;
		}
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(Object->GetClass(), Name);
		return Property ? Cast<T>(Property->GetObjectPropertyValue_InContainer(Object)) : nullptr;
	}

	UFGInventoryComponent* MainInventory(const AFGCharacterPlayer* Player) { return GetObjectProperty<UFGInventoryComponent>(Player, TEXT("mInventory")); }
	UFGInventoryComponent* UploadInventory(const AFGCharacterPlayer* Player) { return GetObjectProperty<UFGInventoryComponent>(Player, TEXT("mUploadInventory")); }

	FString PlayerLabel(const AFGCharacterPlayer* Player)
	{
		const APlayerState* State = Player ? Player->GetPlayerState() : nullptr;
		// On a listen host, say which player it is: in tests both games run under one account and one name.
		const TCHAR* Role = State && Player->GetNetMode() == NM_ListenServer ? (Player->IsLocallyControlled() ? TEXT("[host] ") : TEXT("[joined] ")) : TEXT("");
		return Role + (State ? State->GetPlayerName() : (Player ? Player->GetName() : FString(TEXT("?"))));
	}

	bool HasAuthority(const UWorld* World) { return World && World->GetNetMode() != NM_Client; }

	FString DescribeInventory(const UFGInventoryComponent* Inventory)
	{
		if (!Inventory)
		{
			return TEXT("(none)");
		}
		FString Text = FString::Printf(TEXT("%d slots:"), Inventory->GetSizeLinear());
		int32 Occupied = 0;
		for (int32 Index = 0; Index < Inventory->GetSizeLinear(); ++Index)
		{
			FInventoryStack Stack;
			if (Inventory->GetStackFromIndex(Index, Stack) && Stack.HasItems())
			{
				++Occupied;
				Text += FString::Printf(TEXT(" [%d] %s x%d%s"), Index, *Stack.Item.GetItemClass()->GetName(), Stack.NumItems, Stack.Item.HasState() ? TEXT(" (state)") : TEXT(""));
			}
		}
		return Text + FString::Printf(TEXT(" (%d occupied)"), Occupied);
	}

	int32 CountWorldDrops(UWorld* World)
	{
		int32 Count = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			const FString Name = It->GetClass()->GetName();
			if (Name.Contains(TEXT("Pickup")) || Name.Contains(TEXT("Crate")))
			{
				++Count;
			}
		}
		return Count;
	}

	UClass* FindItemClass(const FString& Wanted)
	{
		UClass* Partial = nullptr;
		for (TObjectIterator<UClass> It; It; ++It)
		{
			UClass* Class = *It;
			if (!Class->IsChildOf(UFGItemDescriptor::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_NewerVersionExists))
			{
				continue;
			}
			const FString Name = Class->GetName();
			if (Name.Equals(Wanted, ESearchCase::IgnoreCase) || Name.Equals(Wanted + TEXT("_C"), ESearchCase::IgnoreCase))
			{
				return Class;
			}
			// Only loaded classes are seen, so an exact name can be missing; a prefix match never picks another kind of item
			// (a "contains" match took SwatchDesc_Concrete_C for Desc_Concrete in the dev3 DS test).
			if (!Partial && Name.StartsWith(Wanted, ESearchCase::IgnoreCase))
			{
				Partial = Class;
			}
		}
		return Partial;
	}

	/** Adds every class referenced by the named property of Object: a class, an array of classes, or (with SubName) objects or structs holding a class. */
	void CollectClasses(const UObject* Object, const TCHAR* Name, TSet<const UClass*>& Out, const TCHAR* SubName = nullptr)
	{
		const FProperty* Property = Object ? FindFProperty<FProperty>(Object->GetClass(), Name) : nullptr;
		if (!Property)
		{
			return;
		}
		auto Handle = [&](const FProperty* Inner, const void* Value)
		{
			if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Inner))
			{
				if (const UClass* Class = Cast<UClass>(ClassProperty->GetObjectPropertyValue(Value)))
				{
					Out.Add(Class);
				}
			}
			else if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Inner))
			{
				if (SubName)
				{
					CollectClasses(ObjectProperty->GetObjectPropertyValue(Value), SubName, Out);
				}
			}
			else if (const FStructProperty* StructProperty = CastField<FStructProperty>(Inner))
			{
				const FClassProperty* Field = SubName ? FindFProperty<FClassProperty>(StructProperty->Struct, SubName) : nullptr;
				if (const UClass* Class = Field ? Cast<UClass>(Field->GetObjectPropertyValue_InContainer(Value)) : nullptr)
				{
					Out.Add(Class);
				}
			}
		};
		const void* Value = Property->ContainerPtrToValuePtr<void>(Object);
		if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(ArrayProperty, Value);
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				Handle(ArrayProperty->Inner, Helper.GetRawPtr(Index));
			}
		}
		else
		{
			Handle(Property, Value);
		}
	}

	/** Items loaded equipment uses: weapon ammo, jetpack fuels, chainsaw fuel and each equipment's cost to use (filters). */
	void CollectEquipmentUse(TMap<const UClass*, FString>& Out)
	{
		for (TObjectIterator<UClass> It; It; ++It)
		{
			const UClass* Class = *It;
			if (!Class->IsChildOf(AFGEquipment::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_NewerVersionExists)
				|| Class->GetName().StartsWith(TEXT("SKEL_")) || Class->GetName().StartsWith(TEXT("REINST_")))
			{
				continue;
			}
			const UObject* Defaults = Class->GetDefaultObject();
			TSet<const UClass*> Items;
			CollectClasses(Defaults, TEXT("mAllowedAmmoClasses"), Items);
			CollectClasses(Defaults, TEXT("mAllowedFuelTypes"), Items, TEXT("mFuelTypeDesc"));
			CollectClasses(Defaults, TEXT("mFuelClass"), Items);
			CollectClasses(Defaults, TEXT("mCostToUse"), Items, TEXT("ItemClass"));
			for (const UClass* Item : Items)
			{
				FString& Users = Out.FindOrAdd(Item);
				Users += (Users.IsEmpty() ? TEXT("") : TEXT(",")) + Class->GetName();
			}
		}
	}

	void DumpWidget(const UWidget* Widget, const int32 Depth, const int32 MaxDepth, TArray<FString>& Out)
	{
		if (!Widget || Depth > MaxDepth)
		{
			return;
		}
		Out.Add(FString::Printf(TEXT("%s%s [%s] variable=%d visibility=%d slot=%s"), *FString::ChrN(Depth * 2, TEXT(' ')), *Widget->GetName(),
			*Widget->GetClass()->GetName(), Widget->bIsVariable ? 1 : 0, static_cast<int32>(Widget->GetVisibility()),
			Widget->Slot ? *Widget->Slot->GetClass()->GetName() : TEXT("-")));
		if (const UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
		{
			for (int32 Index = 0; Index < Panel->GetChildrenCount(); ++Index)
			{
				DumpWidget(Panel->GetChildAt(Index), Depth + 1, MaxDepth, Out);
			}
		}
		if (const UUserWidget* User = Cast<UUserWidget>(Widget); User && User->WidgetTree)
		{
			DumpWidget(User->WidgetTree->RootWidget, Depth + 1, MaxDepth, Out);
		}
	}

	TArray<UUserWidget*> FindLiveWidgets(const UWorld* World, const FString& ClassPart)
	{
		TArray<UUserWidget*> Found;
		for (TObjectIterator<UUserWidget> It; It; ++It)
		{
			UUserWidget* Widget = *It;
			if (Widget->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || Widget->GetWorld() != World || !Widget->GetClass()->GetName().Contains(ClassPart))
			{
				continue;
			}
			Found.Add(Widget);
		}
		return Found;
	}

	TArray<TStrongObjectPtr<UEasyDDSpikeListener>> GListeners;

	void SpikeOut(FOutputDevice& Ar, const FString& Line)
	{
		Ar.Log(Line);
		UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE %s"), *Line);
	}

// ------------------------------------------------------------------ commands
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GSlots(
		TEXT("EasyDD.Dev.Slots"),
		TEXT("EasyDD.Dev.Slots [base] - S1/S2: show upload slot counts; with a number, write UFGPlayerSettings::mDefaultUploadSlots and call each player's OnUploadSlotsUnlocked (host/server)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			static int32 VanillaBase = INDEX_NONE;
			UFGPlayerSettings* Settings = GetMutableDefault<UFGPlayerSettings>();
			if (VanillaBase == INDEX_NONE)
			{
				VanillaBase = Settings->mDefaultUploadSlots;
			}
			const AFGUnlockSubsystem* Unlocks = AFGUnlockSubsystem::Get(World);
			SpikeOut(Ar, FString::Printf(TEXT("net mode %d; vanilla base %d, settings base now %d; unlock subsystem total %d; drops in world %d"),
				static_cast<int32>(World->GetNetMode()), VanillaBase, Settings->mDefaultUploadSlots, Unlocks ? Unlocks->GetCentralStorageNumUploadSlots() : -1, CountWorldDrops(World)));
			if (Args.Num() >= 1)
			{
				if (!HasAuthority(World))
				{
					SpikeOut(Ar, TEXT("Changing slots needs the host or server."));
					return;
				}
				Settings->mDefaultUploadSlots = FCString::Atoi(*Args[0]);
				SpikeOut(Ar, FString::Printf(TEXT("Wrote base %d; unlock subsystem total now %d"), Settings->mDefaultUploadSlots, Unlocks ? Unlocks->GetCentralStorageNumUploadSlots() : -1));
			}
			for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
			{
				AFGCharacterPlayer* Player = *It;
				UFGInventoryComponent* Upload = UploadInventory(Player);
				SpikeOut(Ar, FString::Printf(TEXT("%s: reflection matches inline getters: %d/%d; upload before %s"), *PlayerLabel(Player),
					Upload == Player->GetUploadInventory() ? 1 : 0, MainInventory(Player) == Player->GetInventory() ? 1 : 0, *DescribeInventory(Upload)));
				if (Args.Num() >= 1)
				{
					if (UFunction* Function = Player->FindFunction(TEXT("OnUploadSlotsUnlocked")))
					{
						Player->ProcessEvent(Function, nullptr);
						SpikeOut(Ar, FString::Printf(TEXT("%s: called OnUploadSlotsUnlocked; upload after %s; main %s; drops in world %d"), *PlayerLabel(Player),
							*DescribeInventory(Upload), *DescribeInventory(MainInventory(Player)), CountWorldDrops(World)));
					}
					else
					{
						SpikeOut(Ar, TEXT("OnUploadSlotsUnlocked not found"));
					}
				}
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GResize(
		TEXT("EasyDD.Dev.Resize"),
		TEXT("EasyDD.Dev.Resize <n> - S2: resize every player's upload inventory directly and show what happened to the items (host/server)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			if (Args.Num() != 1 || !HasAuthority(World))
			{
				SpikeOut(Ar, TEXT("Usage on the host/server: EasyDD.Dev.Resize <n>"));
				return;
			}
			for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
			{
				UFGInventoryComponent* Upload = UploadInventory(*It);
				if (!Upload)
				{
					continue;
				}
				SpikeOut(Ar, FString::Printf(TEXT("%s: before %s; main %s; drops %d"), *PlayerLabel(*It), *DescribeInventory(Upload), *DescribeInventory(MainInventory(*It)), CountWorldDrops(World)));
				Upload->Resize(FCString::Atoi(*Args[0]));
				SpikeOut(Ar, FString::Printf(TEXT("%s: after %s; main %s; drops %d"), *PlayerLabel(*It), *DescribeInventory(Upload), *DescribeInventory(MainInventory(*It)), CountWorldDrops(World)));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GFill(
		TEXT("EasyDD.Dev.Fill"),
		TEXT("EasyDD.Dev.Fill <item> <count> <main|upload> - adds items to every player's main or upload inventory (host/server)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			UClass* Item = Args.Num() == 3 ? FindItemClass(Args[0]) : nullptr;
			if (!Item || !HasAuthority(World))
			{
				SpikeOut(Ar, TEXT("Usage on the host/server: EasyDD.Dev.Fill <item> <count> <main|upload> (item not found?)"));
				return;
			}
			for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
			{
				UFGInventoryComponent* Target = Args[2].Equals(TEXT("upload"), ESearchCase::IgnoreCase) ? UploadInventory(*It) : MainInventory(*It);
				const int32 Added = Target ? Target->AddStack(FInventoryStack(FCString::Atoi(*Args[1]), Item), true) : 0;
				SpikeOut(Ar, FString::Printf(TEXT("%s: added %d %s to %s: %s"), *PlayerLabel(*It), Added, *Item->GetName(), *Args[2], *DescribeInventory(Target)));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GMove(
		TEXT("EasyDD.Dev.Move"),
		TEXT("EasyDD.Dev.Move <item> [count] - S4: move items from every player's main inventory into their upload slots on the server."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			UClass* Item = Args.Num() >= 1 ? FindItemClass(Args[0]) : nullptr;
			if (!Item || !HasAuthority(World))
			{
				SpikeOut(Ar, TEXT("Usage on the host/server: EasyDD.Dev.Move <item> [count]"));
				return;
			}
			int32 Budget = Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : MAX_int32;
			const AFGCentralStorageSubsystem* Depot = AFGCentralStorageSubsystem::Get(World);
			SpikeOut(Ar, FString::Printf(TEXT("%s: depot accepts it: %d; depot holds %d, limit %d"), *Item->GetName(),
				Depot ? Depot->CanUploadInventoryItemToCentralStorage(FInventoryItem(Item)) : -1, Depot ? Depot->GetNumItemsFromCentralStorage(Item) : -1,
				Depot ? Depot->GetCentralStorageItemLimit(Item) : -1));
			for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
			{
				UFGInventoryComponent* Main = MainInventory(*It);
				UFGInventoryComponent* Upload = UploadInventory(*It);
				if (!Main || !Upload)
				{
					continue;
				}
				int32 Moved = 0;
				for (int32 Index = 0; Index < Main->GetSizeLinear() && Budget > 0; ++Index)
				{
					FInventoryStack Stack;
					if (!Main->GetStackFromIndex(Index, Stack) || !Stack.HasItems() || Stack.Item.GetItemClass() != Item)
					{
						continue;
					}
					Stack.NumItems = FMath::Min(Stack.NumItems, Budget);
					const int32 Added = Upload->AddStack(Stack, true);
					if (Added > 0)
					{
						Main->RemoveFromIndex(Index, Added);
						Moved += Added;
						Budget -= Added;
					}
				}
				SpikeOut(Ar, FString::Printf(TEXT("%s: moved %d; upload %s; uploading now: %d"), *PlayerLabel(*It), Moved, *DescribeInventory(Upload), (*It)->IsUploadingToCentralStorage() ? 1 : 0));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GWatch(
		TEXT("EasyDD.Dev.Watch"),
		TEXT("EasyDD.Dev.Watch <1|0> - S3: log every item added to or removed from each player's main and upload inventories, with the source/target."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			for (const TStrongObjectPtr<UEasyDDSpikeListener>& Listener : GListeners)
			{
				if (UFGInventoryComponent* Inventory = Listener->Watched.Get())
				{
					Inventory->OnItemAddedDelegate.RemoveDynamic(Listener.Get(), &UEasyDDSpikeListener::OnAdded);
					Inventory->OnItemRemovedDelegate.RemoveDynamic(Listener.Get(), &UEasyDDSpikeListener::OnRemoved);
				}
			}
			GListeners.Reset();
			if (Args.Num() >= 1 && Args[0] == TEXT("0"))
			{
				SpikeOut(Ar, TEXT("Watch off"));
				return;
			}
			for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
			{
				UFGInventoryComponent* Main = MainInventory(*It);
				UFGInventoryComponent* Upload = UploadInventory(*It);
				for (UFGInventoryComponent* Inventory : { Main, Upload })
				{
					if (!Inventory)
					{
						continue;
					}
					TStrongObjectPtr<UEasyDDSpikeListener> Listener(NewObject<UEasyDDSpikeListener>());
					Listener->PlayerName = PlayerLabel(*It);
					Listener->InventoryLabel = Inventory == Main ? TEXT("MAIN") : TEXT("UPLOAD");
					Listener->Watched = Inventory;
					Listener->PlayerMain = Main;
					Listener->PlayerUpload = Upload;
					Inventory->OnItemAddedDelegate.AddDynamic(Listener.Get(), &UEasyDDSpikeListener::OnAdded);
					Inventory->OnItemRemovedDelegate.AddDynamic(Listener.Get(), &UEasyDDSpikeListener::OnRemoved);
					GListeners.Add(Listener);
				}
			}
			SpikeOut(Ar, FString::Printf(TEXT("Watching %d inventories (net mode %d); lines start with SPIKE ADD / SPIKE REMOVE"), GListeners.Num(), static_cast<int32>(World->GetNetMode())));
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GCanUpload(
		TEXT("EasyDD.Dev.CanUpload"),
		TEXT("EasyDD.Dev.CanUpload - S7: for every loaded item, whether the depot accepts it, its kind, and which equipment uses it."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			const AFGCentralStorageSubsystem* Depot = AFGCentralStorageSubsystem::Get(World);
			if (!Depot)
			{
				SpikeOut(Ar, TEXT("No depot subsystem in this world"));
				return;
			}
			TMap<const UClass*, FString> EquipmentUse;
			CollectEquipmentUse(EquipmentUse);
			int32 Total = 0, Accepted = 0;
			for (TObjectIterator<UClass> It; It; ++It)
			{
				UClass* Class = *It;
				if (!Class->IsChildOf(UFGItemDescriptor::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_NewerVersionExists)
					|| Class->GetName().StartsWith(TEXT("SKEL_")) || Class->GetName().StartsWith(TEXT("REINST_")))
				{
					continue;
				}
				const bool bAccepted = Depot->CanUploadInventoryItemToCentralStorage(FInventoryItem(Class));
				++Total;
				Accepted += bAccepted ? 1 : 0;
				const TCHAR* Kind = Class->IsChildOf(UFGConsumableDescriptor::StaticClass()) ? TEXT("consumable")
					: Class->IsChildOf(UFGEquipmentDescriptor::StaticClass()) ? TEXT("equipment")
					: Class->IsChildOf(UFGAmmoType::StaticClass()) ? TEXT("ammo") : TEXT("other");
				const FString* Users = EquipmentUse.Find(Class);
				const bool bInteresting = Users || FCString::Strcmp(Kind, TEXT("other")) != 0 || !bAccepted;
				if (bInteresting || (Args.Num() >= 1 && Args[0] == TEXT("all")))
				{
					UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE ITEM %s accepted=%d kind=%s form=%d stack=%d name=\"%s\"%s%s"), *Class->GetName(), bAccepted ? 1 : 0, Kind,
						static_cast<int32>(UFGItemDescriptor::GetForm(Class)), UFGItemDescriptor::GetStackSize(Class), *UFGItemDescriptor::GetItemName(Class).ToString(),
						Users ? TEXT(" used-by=") : TEXT(""), Users ? **Users : TEXT(""));
				}
			}
			SpikeOut(Ar, FString::Printf(TEXT("%d item classes loaded, %d accepted by the depot, %d used by equipment; details in the log (SPIKE ITEM)"), Total, Accepted, EquipmentUse.Num()));
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GWidgets(
		TEXT("EasyDD.Dev.Widgets"),
		TEXT("EasyDD.Dev.Widgets <class name part> [max depth] - S6: dump the widget tree of every live widget whose class name contains the text."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			const FString Part = Args.Num() >= 1 ? Args[0] : TEXT("CentralStorage");
			const int32 MaxDepth = Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : 12;
			const TArray<UUserWidget*> Widgets = FindLiveWidgets(World, Part);
			for (const UUserWidget* Widget : Widgets)
			{
				FString Chain;
				for (const UObject* Outer = Widget->GetOuter(); Outer; Outer = Outer->GetOuter())
				{
					if (Outer->IsA<UUserWidget>())
					{
						Chain += TEXT(" < ") + Outer->GetClass()->GetName();
					}
				}
				TArray<FString> Lines;
				Lines.Add(FString::Printf(TEXT("== %s (%s) in viewport=%d visible=%d inside%s"), *Widget->GetName(), *Widget->GetClass()->GetPathName(),
					Widget->IsInViewport() ? 1 : 0, Widget->IsVisible() ? 1 : 0, Chain.IsEmpty() ? TEXT(": -") : *Chain));
				DumpWidget(Widget->WidgetTree ? Widget->WidgetTree->RootWidget : nullptr, 1, MaxDepth, Lines);
				for (const FString& Line : Lines)
				{
					UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE WIDGET %s"), *Line);
				}
			}
			SpikeOut(Ar, FString::Printf(TEXT("%d live widgets match '%s'; trees are in the log (SPIKE WIDGET)"), Widgets.Num(), *Part));
		}));

	/** Text of one property value, cut to a readable length. */
	FString SpikeValueText(const FProperty* Property, const void* Container)
	{
		FString Text;
		Property->ExportTextItem_InContainer(Text, Container, nullptr, nullptr, PPF_None);
		return Text.Len() > 240 ? Text.Left(240) + TEXT("...") : Text;
	}

	/** Every property of Object (its class and supers up to Stop) whose value differs from Defaults. */
	void DumpChangedProperties(const UObject* Object, const UObject* Defaults, const UClass* Stop, const FString& Indent, TArray<FString>& Out)
	{
		if (!Object || !Defaults)
		{
			return;
		}
		for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
		{
			const FProperty* Property = *It;
			if (Stop && Property->GetOwnerClass() && Stop->IsChildOf(Property->GetOwnerClass()))
			{
				continue; // declared on an engine base (UWidget/UUserWidget/UPanelSlot): mostly noise
			}
			if (Property->HasAnyPropertyFlags(CPF_Transient | CPF_DuplicateTransient) || Property->Identical_InContainer(Object, Defaults))
			{
				continue;
			}
			Out.Add(FString::Printf(TEXT("%s  . %s = %s"), *Indent, *Property->GetName(), *SpikeValueText(Property, Object)));
		}
	}

	void DumpArchetypeWidget(const UWidget* Widget, const int32 Depth, TArray<FString>& Out, TArray<UClass*>& UserClasses)
	{
		if (!Widget || Depth > 40)
		{
			return;
		}
		const FString Indent = FString::ChrN(Depth * 2, TEXT(' '));
		Out.Add(FString::Printf(TEXT("%s%s [%s] variable=%d visibility=%d slot=%s"), *Indent, *Widget->GetName(), *Widget->GetClass()->GetName(),
			Widget->bIsVariable ? 1 : 0, static_cast<int32>(Widget->GetVisibility()), Widget->Slot ? *Widget->Slot->GetClass()->GetName() : TEXT("-")));
		if (Widget->Slot)
		{
			DumpChangedProperties(Widget->Slot, Widget->Slot->GetClass()->GetDefaultObject(), UPanelSlot::StaticClass(), Indent + TEXT("  slot"), Out);
		}
		DumpChangedProperties(Widget, Widget->GetClass()->GetDefaultObject(), Widget->IsA<UUserWidget>() ? UUserWidget::StaticClass() : UWidget::StaticClass(), Indent, Out);
		if (Widget->IsA<UUserWidget>())
		{
			UserClasses.AddUnique(Widget->GetClass());
		}
		if (const UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
		{
			for (int32 Index = 0; Index < Panel->GetChildrenCount(); ++Index)
			{
				DumpArchetypeWidget(Panel->GetChildAt(Index), Depth + 1, Out, UserClasses);
			}
		}
	}

	/** The design-time tree of a widget Blueprint class, its own variables (with defaults) and functions; queues the user widgets it contains. */
	void DumpWidgetClass(UClass* Class, TArray<FString>& Out, TArray<UClass*>& UserClasses)
	{
		Out.Add(FString::Printf(TEXT("==== CLASS %s (parent %s)"), *Class->GetPathName(), Class->GetSuperClass() ? *Class->GetSuperClass()->GetName() : TEXT("-")));
		const UObject* Defaults = Class->GetDefaultObject();
		for (TFieldIterator<FProperty> It(Class, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			Out.Add(FString::Printf(TEXT("  var %s : %s = %s"), *It->GetName(), *It->GetCPPType(), *SpikeValueText(*It, Defaults)));
		}
		for (TFieldIterator<UFunction> It(Class, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			Out.Add(FString::Printf(TEXT("  fn %s"), *It->GetName()));
		}
		const UWidgetBlueprintGeneratedClass* WidgetClass = Cast<UWidgetBlueprintGeneratedClass>(Class);
		const UWidgetTree* Tree = WidgetClass ? WidgetClass->GetWidgetTreeArchetype() : nullptr;
		if (!Tree || !Tree->RootWidget)
		{
			Out.Add(TEXT("  (no design-time widget tree on this class)"));
			return;
		}
		DumpArchetypeWidget(Tree->RootWidget, 1, Out, UserClasses);
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GWidgetClass(
		TEXT("EasyDD.Dev.WidgetClass"),
		TEXT("EasyDD.Dev.WidgetClass <class path or name> [max classes] - Phase 1: dump a widget Blueprint's design-time tree, variables and functions, ")
		TEXT("then those of the user widgets inside it. Needs no open window (works in the main menu)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			const FString Wanted = Args.Num() >= 1 ? Args[0]
				: FString(TEXT("/Game/FactoryGame/Character/Player/CentralStorageInventory/BPW_CentralStorage_Inventory.BPW_CentralStorage_Inventory_C"));
			const int32 MaxClasses = Args.Num() >= 2 ? FMath::Max(1, FCString::Atoi(*Args[1])) : 8;
			UClass* Root = Wanted.Contains(TEXT("/")) ? StaticLoadClass(UUserWidget::StaticClass(), nullptr, *Wanted) : nullptr;
			if (!Root && !Wanted.Contains(TEXT("/")))
			{
				for (TObjectIterator<UClass> It; It; ++It)
				{
					if (It->IsChildOf(UUserWidget::StaticClass()) && It->GetName().Equals(Wanted, ESearchCase::IgnoreCase))
					{
						Root = *It;
						break;
					}
				}
			}
			if (!Root || !Root->IsChildOf(UUserWidget::StaticClass()))
			{
				SpikeOut(Ar, FString::Printf(TEXT("Widget class %s not found"), *Wanted));
				return;
			}
			TArray<UClass*> Queue = { Root };
			TArray<FString> Lines;
			int32 Done = 0;
			for (; Done < Queue.Num() && Done < MaxClasses; ++Done)
			{
				DumpWidgetClass(Queue[Done], Lines, Queue);
			}
			for (int32 Index = Done; Index < Queue.Num(); ++Index)
			{
				Lines.Add(FString::Printf(TEXT("==== not dumped (limit %d): %s"), MaxClasses, *Queue[Index]->GetPathName()));
			}
			for (const FString& Line : Lines)
			{
				UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE WCLASS %s"), *Line);
			}
			SpikeOut(Ar, FString::Printf(TEXT("Dumped %d widget class(es) starting at %s; %d lines in the log (SPIKE WCLASS)"), Done, *Root->GetName(), Lines.Num()));
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GAutoUpload(
		TEXT("EasyDD.Dev.AutoUpload"),
		TEXT("EasyDD.Dev.AutoUpload <on|off> <only|except> [existing|new] [+item|-item|!item|?item ...] - Phase 2, server side: edits every connected player's auto-upload ")
		TEXT("record (+/- the Auto-upload list, !/? add to/remove from the Never list), the same way a client edit does."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			AEasyDDAutoUploadSubsystem* Subsystem = AEasyDDAutoUploadSubsystem::Get(World);
			if (Args.Num() < 2 || !HasAuthority(World) || !Subsystem)
			{
				SpikeOut(Ar, TEXT("Usage on the host/server: EasyDD.Dev.AutoUpload <on|off> <only|except> [existing|new] [+item -item !item ?item]"));
				return;
			}
			for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
			{
				AFGPlayerController* Player = Cast<AFGPlayerController>(It->Get());
				if (!Player)
				{
					continue;
				}
				Subsystem->BeginEdit(Player);
				for (int32 Index = 2; Index < Args.Num(); ++Index)
				{
					if (Args[Index] == TEXT("existing") || Args[Index] == TEXT("new"))
					{
						Subsystem->SetPlayerExistingItems(Player, Args[Index] == TEXT("existing"));
						continue;
					}
					const TCHAR Op = Args[Index][0];
					UClass* Item = FindItemClass(Args[Index].RightChop(1));
					if (!Item)
					{
						SpikeOut(Ar, FString::Printf(TEXT("No item class matches %s"), *Args[Index]));
						continue;
					}
					const EEasyDDAutoUploadList List = (Op == TEXT('+') || Op == TEXT('-')) ? EEasyDDAutoUploadList::Auto : EEasyDDAutoUploadList::Never;
					Subsystem->StageChange(Player, List, Op == TEXT('+') || Op == TEXT('!'), { TSubclassOf<UFGItemDescriptor>(Item) });
				}
				Subsystem->CommitEdit(Player, Args[0] == TEXT("on"), Args[1] == TEXT("except") ? EEasyDDAutoUploadMode::AllExceptProtected : EEasyDDAutoUploadMode::OnlyListed);
			}
			TArray<FString> Lines;
			Subsystem->DescribeStatus(Lines);
			for (const FString& Line : Lines)
			{
				SpikeOut(Ar, Line);
			}
		}));

	// ---------------------------------------------------------- Phase 1 layout experiment (unattended, single player)

	/** Commands queued by EasyDD.Dev.RunLater. Their clock runs only while a game world with a local player character exists. */
	struct FLaterCommand
	{
		double Due = 0.0;
		FString Command;
		bool bAfterJoin = false;
	};
	TArray<FLaterCommand> GLater;
	double GLaterClock = 0.0;
	/** Runs only on a host, while another player's character is in the world (EasyDD.Dev.RunAfterJoin). */
	double GJoinClock = 0.0;

	bool HasJoinedPlayer(const UWorld* World)
	{
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			const APlayerController* Controller = It->Get();
			const AFGCharacterPlayer* Character = Controller && !Controller->IsLocalController() ? Cast<AFGCharacterPlayer>(Controller->GetPawn()) : nullptr;
			if (Character && Character->HasActorBegunPlay())
			{
				return true;
			}
		}
		return false;
	}
	FTSTicker::FDelegateHandle GLaterTicker;

	UWorld* LocalGameWorld()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (Context.WorldType == EWorldType::Game && World && World->GetNetMode() != NM_DedicatedServer)
			{
				const APlayerController* Controller = World->GetFirstPlayerController();
				const AFGCharacterPlayer* Character = Controller ? Cast<AFGCharacterPlayer>(Controller->GetPawn()) : nullptr;
				if (Character && Character->HasActorBegunPlay())
				{
					return World;
				}
			}
		}
		return nullptr;
	}

	bool TickLater(const float DeltaTime)
	{
		UWorld* World = LocalGameWorld();
		if (!World)
		{
			return true; // main menu or loading: the clock waits
		}
		// At most a quarter second per frame: the first frame after a save loads can take half a minute, and counting it
		// in full made every queued command run at once (layout run, 2026-11-26).
		GLaterClock += FMath::Min(DeltaTime, 0.25f);
		if (World->GetNetMode() == NM_ListenServer && HasJoinedPlayer(World))
		{
			GJoinClock += FMath::Min(DeltaTime, 0.25f);
		}
		for (int32 Index = 0; Index < GLater.Num(); ++Index)
		{
			const double Clock = GLater[Index].bAfterJoin ? GJoinClock : GLaterClock;
			if (GLater[Index].Due <= Clock)
			{
				const FString Command = GLater[Index].Command;
				const TCHAR* Since = GLater[Index].bAfterJoin ? TEXT(" after the join") : TEXT("");
				GLater.RemoveAt(Index--);
				UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE LATER at %.1f s%s: %s"), Clock, Since, *Command);
				// Through the player controller, like the console: that also reaches the viewport's commands (shot).
				if (APlayerController* Controller = World->GetFirstPlayerController())
				{
					Controller->ConsoleCommand(Command, /*bWriteToLog=*/true);
				}
			}
		}
		return true;
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GRunLater(
		TEXT("EasyDD.Dev.RunLater"),
		TEXT("EasyDD.Dev.RunLater <seconds> <command...> - runs a console command that many seconds after a game world with a local player exists (for -ExecCmds, which runs at startup)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			if (Args.Num() < 2)
			{
				SpikeOut(Ar, TEXT("Usage: EasyDD.Dev.RunLater <seconds> <command...>"));
				return;
			}
			FLaterCommand Later;
			Later.Due = FCString::Atod(*Args[0]);
			for (int32 Index = 1; Index < Args.Num(); ++Index)
			{
				Later.Command += (Index > 1 ? TEXT(" ") : TEXT("")) + Args[Index];
			}
			GLater.Add(Later);
			if (!GLaterTicker.IsValid())
			{
				GLaterTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickLater));
			}
			SpikeOut(Ar, FString::Printf(TEXT("Queued for %.1f s after the world is ready: %s"), Later.Due, *Later.Command));
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GRunAfterJoin(
		TEXT("EasyDD.Dev.RunAfterJoin"),
		TEXT("EasyDD.Dev.RunAfterJoin <seconds> <command...> - like RunLater, counted from another player's character entering this host's world."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*, FOutputDevice& Ar)
		{
			if (Args.Num() < 2)
			{
				SpikeOut(Ar, TEXT("Usage: EasyDD.Dev.RunAfterJoin <seconds> <command...>"));
				return;
			}
			FLaterCommand Later;
			Later.Due = FMath::Max(FCString::Atod(*Args[0]), 0.1); // never before anyone joined
			Later.bAfterJoin = true;
			Later.Command = FString::Join(TArrayView<const FString>(Args).RightChop(1), TEXT(" "));
			GLater.Add(Later);
			if (!GLaterTicker.IsValid())
			{
				GLaterTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickLater));
			}
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GSeparatePlayers(
		TEXT("EasyDD.Dev.SeparatePlayers"),
		TEXT("EasyDD.Dev.SeparatePlayers - host: gives joined players their own auto-upload record even under the host's account (two games on one PC)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld*, FOutputDevice& Ar)
		{
			GEasyDDDevSeparatePlayers = true;
			SpikeOut(Ar, TEXT("Joined players now get their own record"));
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GOpenInventory(
		TEXT("EasyDD.Dev.OpenInventory"),
		TEXT("EasyDD.Dev.OpenInventory - toggles the local player's inventory the way the inventory key does (AFGCharacterPlayer::Input_ToggleInventory)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
			AFGCharacterPlayer* Character = Controller ? Cast<AFGCharacterPlayer>(Controller->GetPawn()) : nullptr;
			if (!Character)
			{
				SpikeOut(Ar, TEXT("No local player character"));
				return;
			}
			Character->Input_ToggleInventory(FInputActionValue(true));
			SpikeOut(Ar, TEXT("Toggled the inventory"));
		}));

	/** The upload panel's inventory grid in the open inventory screen, or null. */
	UUserWidget* FindOpenUploadGrid(const UWorld* World, UUserWidget** OutPanel = nullptr)
	{
		for (UUserWidget* Panel : FindLiveWidgets(World, TEXT("BPW_CentralStorage_Inventory")))
		{
			if (Panel->GetCachedWidget().IsValid() && Panel->IsVisible())
			{
				if (OutPanel)
				{
					*OutPanel = Panel;
				}
				return GetObjectProperty<UUserWidget>(Panel, TEXT("mUploadInventory"));
			}
		}
		return nullptr;
	}

	FString DescribeFunction(const UFunction* Function)
	{
		if (!Function)
		{
			return TEXT("(missing)");
		}
		FString Params;
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			Params += FString::Printf(TEXT("%s%s %s%s"), Params.IsEmpty() ? TEXT("") : TEXT(", "), *It->GetCPPType(), *It->GetName(),
				It->HasAnyPropertyFlags(CPF_ReturnParm) ? TEXT(" [return]") : It->HasAnyPropertyFlags(CPF_OutParm) ? TEXT(" [out]") : TEXT(""));
		}
		return FString::Printf(TEXT("(%s) ParmsSize=%d"), *Params, Function->ParmsSize);
	}

	/** Calls a Blueprint function whose parameters are all outputs and returns its int32 result, or INDEX_NONE. */
	int32 CallIntGetter(UObject* Object, const TCHAR* Name)
	{
		UFunction* Function = Object ? Object->FindFunction(Name) : nullptr;
		if (!Function)
		{
			return INDEX_NONE;
		}
		const FIntProperty* Result = nullptr;
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_OutParm | CPF_ReturnParm))
			{
				return INDEX_NONE; // has inputs: not called
			}
			Result = Result ? Result : CastField<FIntProperty>(*It);
		}
		if (!Result)
		{
			return INDEX_NONE;
		}
		uint8* Buffer = static_cast<uint8*>(FMemory_Alloca(FMath::Max<int32>(Function->ParmsSize, 1)));
		FMemory::Memzero(Buffer, Function->ParmsSize);
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			It->InitializeValue_InContainer(Buffer); // parameters only (never the whole ParmsSize buffer as one struct)
		}
		Object->ProcessEvent(Function, Buffer);
		const int32 Value = Result->GetPropertyValue_InContainer(Buffer);
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			It->DestroyValue_InContainer(Buffer);
		}
		return Value;
	}

	// Calls the grid's Init(UFGInventoryComponent*) with the inventory it already shows. Only when Init has exactly one
	// parameter and it is an object parameter; returns what happened.
	FString CallGridInit(UUserWidget* Grid)
	{
		UFunction* Function = Grid->FindFunction(TEXT("Init"));
		UFGInventoryComponent* Inventory = GetObjectProperty<UFGInventoryComponent>(Grid, TEXT("mInventoryComponent"));
		if (!Function || !Inventory)
		{
			return TEXT("NOT done (no Init function or no mInventoryComponent)");
		}
		FObjectPropertyBase* Param = nullptr;
		int32 NumParams = 0;
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			++NumParams;
			Param = CastField<FObjectPropertyBase>(*It);
		}
		if (NumParams != 1 || !Param || !Inventory->IsA(Param->PropertyClass))
		{
			return FString::Printf(TEXT("NOT done (Init has %d parameter(s), expected one inventory component)"), NumParams);
		}
		uint8* Buffer = static_cast<uint8*>(FMemory_Alloca(FMath::Max<int32>(Function->ParmsSize, 1)));
		FMemory::Memzero(Buffer, Function->ParmsSize);
		Param->InitializeValue_InContainer(Buffer); // the parameter only (never the whole ParmsSize buffer as one struct)
		Param->SetObjectPropertyValue_InContainer(Buffer, Inventory);
		Grid->ProcessEvent(Function, Buffer);
		Param->DestroyValue_InContainer(Buffer);
		return FString::Printf(TEXT("done (Init(%s))"), *Inventory->GetName());
	}

	void ReportUploadGrid(UUserWidget* Panel, UUserWidget* Grid, TArray<FString>& Out)
	{
		// Array lengths (mInventorySlots should match the slot count; dev.8 suspected it empty after a rebuild).
		for (TFieldIterator<FArrayProperty> It(Grid->GetClass()); It; ++It)
		{
			FScriptArrayHelper Array(*It, It->ContainerPtrToValuePtr<void>(Grid));
			Out.Add(FString::Printf(TEXT("array %s: %d"), *It->GetName(), Array.Num()));
		}
		for (const TCHAR* Name : { TEXT("mMaxInventoryColumns"), TEXT("mOverrideWidth"), TEXT("mOverridePixelWidth"), TEXT("mUncalculatedWidth"),
			TEXT("mUseLinearSize"), TEXT("mUseSmallSlots"), TEXT("mAlwaysSmallSlot"), TEXT("mAlwaysBigSlot"), TEXT("mKeepWidthRegardlessOfSlotSize"),
			TEXT("mRegularSlotSize"), TEXT("mSmallSlotSize"), TEXT("mIsLockedInventory") })
		{
			const FProperty* Property = FindFProperty<FProperty>(Grid->GetClass(), Name);
			Out.Add(FString::Printf(TEXT("var %s = %s"), Name, Property ? *SpikeValueText(Property, Grid) : TEXT("(missing)")));
		}
		for (const TCHAR* Name : { TEXT("CreateAllSlots"), TEXT("ClearAllSlots"), TEXT("Init"), TEXT("OnInventoryResized"), TEXT("GetWidth"),
			TEXT("CalcIndex"), TEXT("GetSqrtOfLinearSize"), TEXT("CalculateWidthFromPixelOverride"), TEXT("AnimateNewSlots"), TEXT("CreateSlot") })
		{
			Out.Add(FString::Printf(TEXT("fn %s %s"), Name, *DescribeFunction(Grid->FindFunction(Name))));
		}
		Out.Add(FString::Printf(TEXT("GetWidth() = %d"), CallIntGetter(Grid, TEXT("GetWidth"))));
		const UFGInventoryComponent* Inventory = GetObjectProperty<UFGInventoryComponent>(Grid, TEXT("mInventoryComponent"));
		Out.Add(FString::Printf(TEXT("inventory slots: %d"), Inventory ? Inventory->GetSizeLinear() : -1));
		if (const UUniformGridPanel* Slots = GetObjectProperty<UUniformGridPanel>(Grid, TEXT("mSlots")))
		{
			int32 MaxRow = -1, MaxColumn = -1;
			for (int32 Index = 0; Index < Slots->GetChildrenCount(); ++Index)
			{
				if (const UUniformGridSlot* Slot = Cast<UUniformGridSlot>(Slots->GetChildAt(Index)->Slot))
				{
					MaxRow = FMath::Max(MaxRow, Slot->GetRow());
					MaxColumn = FMath::Max(MaxColumn, Slot->GetColumn());
				}
			}
			Out.Add(FString::Printf(TEXT("mSlots: %d children, %d rows x %d columns, visibility=%d, desired %s, local %s"), Slots->GetChildrenCount(), MaxRow + 1, MaxColumn + 1,
				static_cast<int32>(Slots->GetVisibility()), *Slots->GetDesiredSize().ToString(), *Slots->GetCachedGeometry().GetLocalSize().ToString()));
			if (const UWidget* First = Slots->GetChildrenCount() > 0 ? Slots->GetChildAt(0) : nullptr)
			{
				Out.Add(FString::Printf(TEXT("first slot widget %s [%s] visibility=%d desired %s local %s"), *First->GetName(), *First->GetClass()->GetName(),
					static_cast<int32>(First->GetVisibility()), *First->GetDesiredSize().ToString(), *First->GetCachedGeometry().GetLocalSize().ToString()));
			}
		}
		// The parent chain up to the panel, with each level's slot settings, size and siblings.
		for (UWidget* Widget = Grid; Widget; Widget = Widget->GetParent())
		{
			const UPanelWidget* Parent = Widget->GetParent();
			Out.Add(FString::Printf(TEXT("chain %s [%s] variable=%d visibility=%d rendered=%d desired %s local %s, %d sibling(s) in %s"), *Widget->GetName(), *Widget->GetClass()->GetName(),
				Widget->bIsVariable ? 1 : 0, static_cast<int32>(Widget->GetVisibility()), Widget->IsRendered() ? 1 : 0,
				*Widget->GetDesiredSize().ToString(), *Widget->GetCachedGeometry().GetLocalSize().ToString(),
				Parent ? Parent->GetChildrenCount() - 1 : 0, Parent ? *Parent->GetName() : TEXT("-")));
			if (Widget->Slot)
			{
				DumpChangedProperties(Widget->Slot, Widget->Slot->GetClass()->GetDefaultObject(), UPanelSlot::StaticClass(), TEXT("   slot"), Out);
			}
			if (Parent)
			{
				for (int32 Index = 0; Index < Parent->GetChildrenCount(); ++Index)
				{
					const UWidget* Sibling = Parent->GetChildAt(Index);
					if (Sibling != Widget)
					{
						Out.Add(FString::Printf(TEXT("   sibling %d: %s [%s] variable=%d visibility=%d local %s"), Index, *Sibling->GetName(), *Sibling->GetClass()->GetName(),
							Sibling->bIsVariable ? 1 : 0, static_cast<int32>(Sibling->GetVisibility()), *Sibling->GetCachedGeometry().GetLocalSize().ToString()));
						if (Sibling->Slot)
						{
							DumpChangedProperties(Sibling->Slot, Sibling->Slot->GetClass()->GetDefaultObject(), UPanelSlot::StaticClass(), TEXT("      slot"), Out);
						}
					}
				}
			}
			if (Widget == Panel)
			{
				break;
			}
		}
	}

	// Experiment for the real layout: make the upload area <Px> taller, upward, and the depot list above it that much shorter.
	// Works on the canvas that holds the grid (or the box it was wrapped in): a child stretched down to the bottom (the list)
	// gets a larger bottom margin; the grid, mUploadBG and mDragFeedback, if pinned to the bottom, get taller with their bottom
	// edge kept. Everything else (icons, progress, the drag text, search) is left alone. Each change is logged before/after.
	void GrowUploadArea(UUserWidget* Grid, float Px, TArray<FString>& Lines)
	{
		UWidget* Area = Grid;
		while (Area && !Cast<UCanvasPanelSlot>(Area->Slot))
		{
			Area = Area->GetParent();
		}
		UPanelWidget* Canvas = Area ? Area->GetParent() : nullptr;
		if (!Canvas)
		{
			Lines.Add(TEXT("grow: no canvas above the grid"));
			return;
		}
		for (int32 Index = 0; Index < Canvas->GetChildrenCount(); ++Index)
		{
			UWidget* Child = Canvas->GetChildAt(Index);
			UCanvasPanelSlot* Slot = Child ? Cast<UCanvasPanelSlot>(Child->Slot) : nullptr;
			if (!Slot)
			{
				continue;
			}
			FAnchorData Layout = Slot->GetLayout();
			const FString Before = FString::Printf(TEXT("anchors Y %.2f-%.2f, alignment Y %.2f, offsets T %.1f B %.1f"),
				Layout.Anchors.Minimum.Y, Layout.Anchors.Maximum.Y, Layout.Alignment.Y, Layout.Offsets.Top, Layout.Offsets.Bottom);
			const bool bStretchToBottom = Layout.Anchors.Minimum.Y < 1.0 && Layout.Anchors.Maximum.Y >= 1.0;
			const bool bPinnedToBottom = Layout.Anchors.Minimum.Y >= 1.0 && Layout.Anchors.Maximum.Y >= 1.0;
			const FString Name = Child->GetName();
			const bool bAreaPart = Child == Area || Name == TEXT("mUploadBG") || Name == TEXT("mDragFeedback");
			const TCHAR* Change = TEXT("left alone");
			if (bStretchToBottom && !bAreaPart)
			{
				Layout.Offsets.Bottom += Px;   // stretched: Bottom is the margin from the bottom edge
				Change = TEXT("bottom margin grown");
			}
			else if (bAreaPart && bPinnedToBottom)
			{
				Layout.Offsets.Bottom += Px;   // pinned: Bottom is the height; keep the bottom edge (Top + (1 - alignment) * height)
				Layout.Offsets.Top -= static_cast<float>(Px * (1.0 - Layout.Alignment.Y));
				Change = TEXT("height grown upward");
			}
			else if (bAreaPart)
			{
				Change = TEXT("left alone (area part, but not pinned to the bottom)");
			}
			Slot->SetLayout(Layout);
			Lines.Add(FString::Printf(TEXT("grow %+.0f: %s %s: %s -> offsets T %.1f B %.1f"), Px, *Name, Change, *Before, Layout.Offsets.Top, Layout.Offsets.Bottom));
		}
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GUploadGrid(
		TEXT("EasyDD.Dev.UploadGrid"),
		TEXT("EasyDD.Dev.UploadGrid [columns] [scroll rows] - Phase 1 layout: reports the open upload panel's grid (variables, functions, rows/columns, the parent chain); ")
		TEXT("with columns, sets mMaxInventoryColumns and rebuilds the slots; with scroll rows, also puts the grid in a scroll box that tall."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			UUserWidget* Panel = nullptr;
			UUserWidget* Grid = FindOpenUploadGrid(World, &Panel);
			if (!Grid)
			{
				SpikeOut(Ar, TEXT("UploadGrid: no open upload panel (open the inventory first)"));
				return;
			}
			TArray<FString> Lines;
			// Settings as key=value (any order), then "rebuild" if given:
			//   <grid variable>=<value>  any bool/int/float variable of the grid (mUseLinearSize=false, mOverrideWidth=9, ...)
			//   height=<px>              the grid's canvas slot height (Offsets.Bottom with its current anchors)
			//   grow=<px>                upload area <px> taller (upward), the depot list that much shorter (GrowUploadArea)
			//   wrap=<rows>              move the grid into a scroll box <rows> tall (empties it: add "rebuild", which runs after)
			//   rebuild                  ClearAllSlots + CreateAllSlots
			//   reinit                   Init(<its inventory>) again, after rebuild if both are given
			//   scroll=<px>              the scroll box's offset (after wrap and rebuild)
			//   <columns> [<rows>]       old positional form: mMaxInventoryColumns=<columns> rebuild [wrap=<rows>]
			TArray<FString> Ops = Args;
			if (Ops.Num() >= 1 && Ops[0].IsNumeric())
			{
				TArray<FString> Converted = { FString(TEXT("mMaxInventoryColumns=")) + Ops[0], FString(TEXT("rebuild")) };
				if (Ops.Num() >= 2 && Ops[1].IsNumeric())
				{
					Converted.Add(FString(TEXT("wrap=")) + Ops[1]);
				}
				Ops = Converted;
			}
			int32 WrapRows = 0;
			float ScrollOffset = -1.f;
			bool bRebuildWanted = false;
			bool bReinitWanted = false;
			for (const FString& Op : Ops)
			{
				FString Key, Value;
				if (Op.Equals(TEXT("rebuild"), ESearchCase::IgnoreCase))
				{
					bRebuildWanted = true;
					continue;
				}
				if (Op.Equals(TEXT("reinit"), ESearchCase::IgnoreCase))
				{
					bReinitWanted = true;
					continue;
				}
				if (!Op.Split(TEXT("="), &Key, &Value))
				{
					Lines.Add(FString::Printf(TEXT("ignored argument %s"), *Op));
					continue;
				}
				if (Key.Equals(TEXT("wrap"), ESearchCase::IgnoreCase))
				{
					WrapRows = FMath::Max(1, FCString::Atoi(*Value));
					continue;
				}
				if (Key.Equals(TEXT("scroll"), ESearchCase::IgnoreCase))
				{
					ScrollOffset = FCString::Atof(*Value);
					continue;
				}
				if (Key.Equals(TEXT("grow"), ESearchCase::IgnoreCase))
				{
					GrowUploadArea(Grid, FCString::Atof(*Value), Lines);
					continue;
				}
				if (Key.Equals(TEXT("height"), ESearchCase::IgnoreCase))
				{
					if (UCanvasPanelSlot* Canvas = Cast<UCanvasPanelSlot>(Grid->Slot))
					{
						FAnchorData Layout = Canvas->GetLayout();
						Layout.Offsets.Bottom = FCString::Atof(*Value);
						Canvas->SetLayout(Layout);
						Lines.Add(FString::Printf(TEXT("set the grid's canvas slot height (Offsets.Bottom) to %s"), *Value));
					}
					else
					{
						Lines.Add(TEXT("height: the grid's slot is not a canvas slot"));
					}
					continue;
				}
				FProperty* Property = FindFProperty<FProperty>(Grid->GetClass(), *Key);
				if (!Property || !(Property->IsA<FBoolProperty>() || Property->IsA<FIntProperty>() || Property->IsA<FFloatProperty>() || Property->IsA<FDoubleProperty>()))
				{
					Lines.Add(FString::Printf(TEXT("no bool/int/float grid variable named %s"), *Key));
					continue;
				}
				const TCHAR* Text = *Value;
				Property->ImportText_InContainer(Text, Grid, Grid, PPF_None);
				Lines.Add(FString::Printf(TEXT("set %s=%s (now %s)"), *Key, *Value, *SpikeValueText(Property, Grid)));
			}
			// The move empties the grid (its Destruct clears the slots), so "rebuild" runs after it.
			if (WrapRows > 0 && Grid->GetParent() && !Grid->GetParent()->IsA<UScrollBox>())
			{
				const int32 Rows = WrapRows;
				UPanelWidget* Parent = Grid->GetParent();
				UPanelSlot* OldSlot = Grid->Slot;
				USizeBox* Size = NewObject<USizeBox>(Parent);
				UScrollBox* Scroll = NewObject<UScrollBox>(Size);
				const double SlotSize = 44.0 + 2.0;   // small slots measured 44 px, rows 46 px apart (dev.7 layout run)
				Size->SetMaxDesiredHeight(static_cast<float>(Rows * SlotSize));
				Size->AddChild(Scroll);
				const int32 Index = Parent->GetChildIndex(Grid);
				UCanvasPanelSlot* OldCanvas = Cast<UCanvasPanelSlot>(OldSlot);
				const FAnchorData Layout = OldCanvas ? OldCanvas->GetLayout() : FAnchorData();
				const bool bAutoSize = OldCanvas ? OldCanvas->GetAutoSize() : false;
				Grid->RemoveFromParent();
				Scroll->AddChild(Grid);
				UPanelSlot* NewSlot = Parent->InsertChildAt(Index, Size);
				if (UCanvasPanelSlot* NewCanvas = Cast<UCanvasPanelSlot>(NewSlot); NewCanvas && OldCanvas)
				{
					NewCanvas->SetLayout(Layout);
					NewCanvas->SetAutoSize(bAutoSize);
				}
				Lines.Add(FString::Printf(TEXT("wrapped the grid in a scroll box of at most %d rows (%.0f px) inside %s [%s], slot %s"), Rows, Rows * SlotSize,
					*Parent->GetName(), *Parent->GetClass()->GetName(), NewSlot ? *NewSlot->GetClass()->GetName() : TEXT("-")));
			}
			if (bRebuildWanted)
			{
				UFunction* Clear = Grid->FindFunction(TEXT("ClearAllSlots"));
				UFunction* Create = Grid->FindFunction(TEXT("CreateAllSlots"));
				// Clear only if the slots can be created again, or the grid would be left empty.
				const bool bRebuild = Clear && Create && Clear->ParmsSize == 0 && Create->ParmsSize == 0;
				if (bRebuild)
				{
					Grid->ProcessEvent(Clear, nullptr);
					Grid->ProcessEvent(Create, nullptr);
				}
				Lines.Add(FString::Printf(TEXT("rebuild %s"),
					bRebuild ? TEXT("done (ClearAllSlots + CreateAllSlots)") : TEXT("NOT done (ClearAllSlots/CreateAllSlots missing or have parameters)")));
			}
			if (bReinitWanted)
			{
				// The grid's own setup path, called again with its current inventory. dev.7-2/dev.8: ClearAllSlots + CreateAllSlots
				// may leave mInventorySlots empty (a Blueprint warning per upload afterwards); this checks Init instead.
				Lines.Add(FString::Printf(TEXT("reinit %s"), *CallGridInit(Grid)));
			}
			if (ScrollOffset >= 0.f)
			{
				if (UScrollBox* Scroll = Cast<UScrollBox>(Grid->GetParent()))
				{
					Scroll->SetScrollOffset(ScrollOffset);
					Lines.Add(FString::Printf(TEXT("scroll offset set to %.0f (end %.0f)"), ScrollOffset, Scroll->GetScrollOffsetOfEnd()));
				}
				else
				{
					Lines.Add(TEXT("scroll: the grid is not in a scroll box (use wrap=<rows> first)"));
				}
			}
			ReportUploadGrid(Panel, Grid, Lines);
			for (const FString& Line : Lines)
			{
				UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE GRID %s"), *Line);
			}
			SpikeOut(Ar, FString::Printf(TEXT("UploadGrid: %d lines in the log (SPIKE GRID)"), Lines.Num()));
		}));

	/** The live auto-upload bar or picker of this world (not the panel template's). */
	template <typename T>
	T* FindLiveAutoUploadWidget(UWorld* World)
	{
		for (TObjectIterator<T> It; It; ++It)
		{
			if (!It->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) && It->GetWorld() == World && It->GetCachedWidget().IsValid())
			{
				return *It;
			}
		}
		return nullptr;
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GAutoUploadUI(
		TEXT("EasyDD.Dev.AutoUploadUI"),
		TEXT("EasyDD.Dev.AutoUploadUI <toggle | open | mode only|except | pick <item> | search <text> | done | focusedit | state> - drives the depot panel's ")
		TEXT("auto-upload bar and picker the way their buttons do (the inventory must be open); state reports the picker and scroll offsets."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			UEasyDDAutoUploadBar* Bar = FindLiveAutoUploadWidget<UEasyDDAutoUploadBar>(World);
			UEasyDDAutoUploadPicker* Picker = FindLiveAutoUploadWidget<UEasyDDAutoUploadPicker>(World);
			const FString Op = Args.Num() > 0 ? Args[0].ToLower() : FString();
			const FString Arg = Args.Num() > 1 ? Args[1] : FString();
			FString Result;
			if (!Bar || !Picker)
			{
				Result = FString::Printf(TEXT("no live bar/picker (bar %s, picker %s); open the inventory first"), Bar ? TEXT("yes") : TEXT("no"), Picker ? TEXT("yes") : TEXT("no"));
			}
			else if (Op == TEXT("toggle"))
			{
				Bar->Toggle();
				Result = TEXT("toggled");
			}
			else if (Op == TEXT("open"))
			{
				Picker->Open();
				Result = Picker->IsOpen() ? TEXT("picker open") : TEXT("picker NOT open (no state from the server yet?)");
			}
			else if (Op == TEXT("mode"))
			{
				Picker->SetMode(Arg.Equals(TEXT("except"), ESearchCase::IgnoreCase) ? EEasyDDAutoUploadMode::AllExceptProtected : EEasyDDAutoUploadMode::OnlyListed);
				Result = TEXT("mode set");
			}
			else if (Op == TEXT("pick"))
			{
				UClass* Item = FindItemClass(Arg);
				if (Item)
				{
					Picker->TogglePick(Item);
				}
				Result = Item ? FString::Printf(TEXT("toggled %s"), *Item->GetName()) : FString::Printf(TEXT("no item %s"), *Arg);
			}
			else if (Op == TEXT("search"))
			{
				Picker->SetFilter(Arg);
				Result = FString::Printf(TEXT("filter '%s'"), *Arg);
			}
			else if (Op == TEXT("done"))
			{
				Picker->Done();
				Result = TEXT("done (sent)");
			}
			else if (Op == TEXT("focusedit"))
			{
				Bar->FocusEdit();
				Result = TEXT("focus given to Edit...");
			}
			else if (Op == TEXT("state"))
			{
				// For input tests (TestHelper): is the picker open, and how far are its list and the upload slots scrolled.
				auto Scroll = [](const UUserWidget* Owner, const TCHAR* Name)
				{
					const UScrollBox* Box = Owner && Owner->WidgetTree ? Cast<UScrollBox>(Owner->WidgetTree->FindWidget(FName(Name))) : nullptr;
					return Box ? FString::Printf(TEXT("%.0f of %.0f"), Box->GetScrollOffset(), Box->GetScrollOffsetOfEnd()) : FString(TEXT("none"));
				};
				UUserWidget* Panel = nullptr;
				FindOpenUploadGrid(World, &Panel);
				// dev.21: in chain 03c a screenshot showed no picker while this said "open"; these tell a second panel or a
				// hidden picker apart.
				int32 LivePickers = 0;
				int32 OpenPickers = 0;
				for (TObjectIterator<UEasyDDAutoUploadPicker> It; It; ++It)
				{
					if (!It->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) && It->GetWorld() == World && It->GetCachedWidget().IsValid())
					{
						++LivePickers;
						OpenPickers += It->IsOpen() ? 1 : 0;
					}
				}
				const UEnum* VisEnum = StaticEnum<ESlateVisibility>();
				const TSharedPtr<SWidget> PickerSlate = Picker->GetCachedWidget();
				Result = FString::Printf(TEXT("state: picker %s, %d picked, picker scroll %s, upload scroll %s; picker visibility %s, slate %s, ")
					TEXT("live pickers %d (open %d); name line '%s'; bar '%s'"), Picker->IsOpen() ? TEXT("open") : TEXT("closed"), Picker->NumPicked(),
					*Scroll(Picker, TEXT("GridScroll")), *Scroll(Panel, TEXT("EasyDD_UploadScroll")),
					*VisEnum->GetNameStringByValue(static_cast<int64>(Picker->GetVisibility())),
					PickerSlate.IsValid() ? *PickerSlate->GetVisibility().ToString() : TEXT("none"), LivePickers, OpenPickers,
					*Picker->GetNameLine().ToString().TrimStartAndEnd(), *Bar->GetSummary().ToString());
			}
			else
			{
				Result = TEXT("usage: toggle | open | mode only|except | pick <item> | search <text> | done | focusedit | state");
			}
			SpikeOut(Ar, FString::Printf(TEXT("AutoUploadUI: %s"), *Result));
		}));

	/** One press of the walk to an item (EasyDD.Dev.PadPick); true while it is still under way. */
	bool TickPadPick(const TWeakObjectPtr<UClass> Item, const TSharedRef<int32> Presses)
	{
		UWorld* World = LocalGameWorld();
		const UEasyDDAutoUploadPicker* Picker = World ? FindLiveAutoUploadWidget<UEasyDDAutoUploadPicker>(World) : nullptr;
		APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
		if (!Item.IsValid() || !Picker || !Picker->IsOpen() || !Controller)
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE PadPick: FAILED, the picker is not open"));
			return false;
		}
		int32 Columns = 1;
		const TArray<const UEasyDDAutoUploadTile*> Shown = Picker->ShownTiles(Columns);
		const int32 Target = Shown.IndexOfByPredicate([&Item](const UEasyDDAutoUploadTile* Tile) { return Tile->Item.Get() == Item.Get(); });
		const int32 Focused = Shown.IndexOfByKey(Picker->GetFocusedTile());
		if (Target == INDEX_NONE || ++*Presses > 80)
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE PadPick: FAILED, %s %s"), *Item->GetName(), Target == INDEX_NONE ? TEXT("has no tile") : TEXT("not reached in 80 presses"));
			return false;
		}
		const TCHAR* Key = TEXT("Down"); // from the mode buttons, into the list
		if (Focused == Target)
		{
			Key = TEXT("A");
		}
		else if (Focused != INDEX_NONE && Focused / Columns != Target / Columns)
		{
			Key = Focused / Columns < Target / Columns ? TEXT("Down") : TEXT("Up");
		}
		else if (Focused != INDEX_NONE)
		{
			Key = Focused < Target ? TEXT("Right") : TEXT("Left");
		}
		Controller->ConsoleCommand(FString::Printf(TEXT("TestHelper.Pad %s 0.05"), Key), /*bWriteToLog=*/true);
		if (Focused == Target)
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE PadPick: A on %s after %d presses (%s)"), *Item->GetName(), *Presses - 1, *Picker->GetNameLine().ToString());
			return false;
		}
		return true;
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GPadPick(
		TEXT("EasyDD.Dev.PadPick"),
		TEXT("EasyDD.Dev.PadPick <item> - with the picker open: walks to the item's tile with real D-pad presses (TestHelper.Pad) and presses A on it."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*, FOutputDevice& Ar)
		{
			UClass* Item = Args.Num() == 1 ? FindItemClass(Args[0]) : nullptr;
			if (!Item)
			{
				SpikeOut(Ar, TEXT("PadPick: FAILED, usage: EasyDD.Dev.PadPick <item> (item not found?)"));
				return;
			}
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Item = TWeakObjectPtr<UClass>(Item), Presses = MakeShared<int32>(0)](float)
			{
				return TickPadPick(Item, Presses);
			}), 0.25f);
		}));

	/**
	 * dev.23: the game's keybindings along player 0's focus path, root first. For each UFGUserWidget: its class defaults,
	 * the live list the game's key handling uses (AllKeybindings), whether each binding's focus widget condition holds now,
	 * and the hints it would show. pad_sp chain 04b: the depot panel's class defaults are empty, yet D-pad Down is taken
	 * there and "Y Auto-upload" never showed; this says which widget holds what.
	 */
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GKeys(
		TEXT("EasyDD.Dev.Keys"),
		TEXT("EasyDD.Dev.Keys - lists the game's keybindings and key hints of every UFGUserWidget in player 0's focus path."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld*, FOutputDevice& Ar)
		{
			const TSharedPtr<FSlateUser> User = FSlateApplication::IsInitialized() ? FSlateApplication::Get().GetUser(0) : nullptr;
			if (!User.IsValid())
			{
				SpikeOut(Ar, TEXT("Keys: no Slate user 0"));
				return;
			}
			const FWeakWidgetPath& Path = User->GetWeakFocusPath();
			const TSharedPtr<SWidget> Leaf = User->GetFocusedWidget();
			SpikeOut(Ar, FString::Printf(TEXT("Keys: focus path of %d widgets, leaf %s[%s]"), Path.Widgets.Num(),
				Leaf.IsValid() ? *Leaf->GetTypeAsString() : TEXT("none"), Leaf.IsValid() ? *Leaf->GetTag().ToString() : TEXT("")));
			for (int32 Depth = 0; Depth < Path.Widgets.Num(); ++Depth)
			{
				const TSharedPtr<SWidget> Slate = Path.Widgets[Depth].Pin();
				UFGUserWidget* Widget = Slate.IsValid() ? UFGUserWidget::FromSlateWidget(*Slate) : nullptr;
				if (!Widget)
				{
					continue;
				}
				const UFGUserWidget* Defaults = GetDefault<UFGUserWidget>(Widget->GetClass());
				// AllKeybindings is private. In 1.2.5.1 it sits 64 bytes after Keybindings (pdblayout: 936 and 1000, in the
				// game's PDB and in this module's alike). Spike builds only.
				const TArray<FFGKeybinding>& Live = *reinterpret_cast<const TArray<FFGKeybinding>*>(reinterpret_cast<const uint8*>(&Widget->Keybindings) + 64);
				SpikeOut(Ar, FString::Printf(TEXT("Keys: [%d] %s (%s): class defaults %d, live %d, useParent %d, ignoreDefaults %d, popup %d"),
					Depth, *Widget->GetName(), *Widget->GetClass()->GetName(), Defaults->Keybindings.Num(), Live.Num(),
					Defaults->bUseParentKeybindings ? 1 : 0, Widget->bIgnoreDefaultKeybindings ? 1 : 0, Widget->bIsPopup ? 1 : 0));
				if (Live.Num() < 0 || Live.Num() > 256 || Live.Max() < Live.Num())
				{
					SpikeOut(Ar, TEXT("Keys:     live list looks wrong (layout changed?); skipped"));
					continue;
				}
				for (const FFGKeybinding& Binding : Live)
				{
					const bool bHasFocusWidget = !Binding.FocusWidget.GetFName().IsNone();
					const bool bActive = !bHasFocusWidget || Widget->IsFocusWidgetForKeybindFound(Binding);
					const UFGUserWidget* Delegate = Binding.DelegateWidget;
					const FString DelegateName = Delegate && Delegate->IsValidLowLevelFast() ? Delegate->GetName() : FString(Delegate ? TEXT("(invalid)") : TEXT("-"));
					SpikeOut(Ar, FString::Printf(TEXT("Keys:     %s%s%s v%d '%s' down=%s up=%s long=%s focus=%s eval=%d delegate=%s -> %s"),
						*Binding.Key.ToString(), Binding.ComboKey.IsValid() ? TEXT("+") : TEXT(""), Binding.ComboKey.IsValid() ? *Binding.ComboKey.ToString() : TEXT(""),
						static_cast<int32>(Binding.Variant), *Binding.HintText.ToString(), *Binding.Callback.ToString(), *Binding.OnKeyUpCallback.ToString(),
						*Binding.OnLongPressKeyDownCallback.ToString(), *Binding.FocusWidget.GetFName().ToString(), Binding.EvaluationMethod, *DelegateName,
						bActive ? TEXT("active") : TEXT("inactive")));
				}
				TArray<FFGKeyHint> Hints;
				Widget->GetKeyHints(Hints);
				for (const FFGKeyHint& Hint : Hints)
				{
					SpikeOut(Ar, FString::Printf(TEXT("Keys:     hint %s '%s' tag %s%s"), *Hint.Key.ToString(), *Hint.HintText.ToString(), *Hint.HintTag.ToString(), Hint.Disabled ? TEXT(" (disabled)") : TEXT("")));
				}
			}
		}));

	/** One brush in short form: what it draws, how, and its tint. */
	FString DescribeBrush(const FSlateBrush& Brush)
	{
		const UObject* Resource = Brush.GetResourceObject();
		return FString::Printf(TEXT("res=%s drawAs=%d tint=%s size=%.0fx%.0f"), Resource ? *Resource->GetPathName() : TEXT("none"),
			static_cast<int32>(Brush.DrawAs.GetValue()), *Brush.TintColor.GetSpecifiedColor().ToString(), Brush.ImageSize.X, Brush.ImageSize.Y);
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GDonorCheck(
		TEXT("EasyDD.Dev.DonorCheck"),
		TEXT("EasyDD.Dev.DonorCheck <on | off | dump> - sets the depot panel's own option checkbox (mGrabFromCenralStorage) with ")
		TEXT("SetChecked_NoNotify (the game setting is not changed) and logs how it draws itself (SPIKE DONOR)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			const FString Op = Args.Num() > 0 ? Args[0].ToLower() : TEXT("dump");
			int32 Found = 0;
			for (UUserWidget* Panel : FindLiveWidgets(World, TEXT("BPW_CentralStorage_Inventory")))
			{
				UUserWidget* Donor = Panel->WidgetTree ? Cast<UUserWidget>(Panel->WidgetTree->FindWidget(TEXT("mGrabFromCenralStorage"))) : nullptr;
				if (!Donor || !Donor->WidgetTree)
				{
					continue;
				}
				++Found;
				if (Op == TEXT("on") || Op == TEXT("off"))
				{
					UFunction* Function = Donor->FindFunction(TEXT("SetChecked_NoNotify"));
					if (!Function)
					{
						SpikeOut(Ar, TEXT("DonorCheck: no SetChecked_NoNotify"));
						return;
					}
					// Parameters only (never InitializeStruct the whole ParmsSize buffer: it holds the locals too).
					TArray<uint8> Params;
					Params.SetNumZeroed(Function->ParmsSize);
					bool bSet = false;
					for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
					{
						It->InitializeValue_InContainer(Params.GetData());
						if (const FBoolProperty* Bool = CastField<FBoolProperty>(*It); Bool && !bSet)
						{
							Bool->SetPropertyValue_InContainer(Params.GetData(), Op == TEXT("on"));
							bSet = true;
						}
					}
					Donor->ProcessEvent(Function, Params.GetData());
					for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
					{
						It->DestroyValue_InContainer(Params.GetData());
					}
					SpikeOut(Ar, FString::Printf(TEXT("DonorCheck: SetChecked_NoNotify(%s) called (bool param %s)"), *Op, bSet ? TEXT("found") : TEXT("NOT found")));
				}
				if (const FBoolProperty* IsChecked = FindFProperty<FBoolProperty>(Donor->GetClass(), TEXT("mIsChecked")))
				{
					UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE DONOR mIsChecked=%d"), IsChecked->GetPropertyValue_InContainer(Donor) ? 1 : 0);
				}
				for (const TCHAR* Name : {TEXT("mUnchecked"), TEXT("mChecked"), TEXT("mUncheckedHover"), TEXT("mCheckedHover")})
				{
					if (const FStructProperty* Property = FindFProperty<FStructProperty>(Donor->GetClass(), Name); Property && Property->Struct == FSlateBrush::StaticStruct())
					{
						UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE DONOR %s: %s"), Name, *DescribeBrush(*Property->ContainerPtrToValuePtr<FSlateBrush>(Donor)));
					}
				}
				Donor->WidgetTree->ForEachWidget([](UWidget* Child)
				{
					FString Line = FString::Printf(TEXT("%s [%s] vis=%d renderOpacity=%.2f"), *Child->GetName(), *Child->GetClass()->GetName(),
						static_cast<int32>(Child->GetVisibility()), Child->GetRenderOpacity());
					if (const UImage* Image = Cast<UImage>(Child))
					{
						Line += FString::Printf(TEXT(" color=%s brush{%s}"), *Image->GetColorAndOpacity().ToString(), *DescribeBrush(Image->GetBrush()));
					}
					else if (const UBorder* Border = Cast<UBorder>(Child))
					{
						Line += FString::Printf(TEXT(" brushColor=%s contentColor=%s background{%s}"), *Border->GetBrushColor().ToString(),
							*Border->GetContentColorAndOpacity().ToString(), *DescribeBrush(Border->Background));
					}
					else if (const UButton* Button = Cast<UButton>(Child))
					{
						Line += FString::Printf(TEXT(" color=%s bg=%s normal{%s}"), *Button->GetColorAndOpacity().ToString(),
							*Button->GetBackgroundColor().ToString(), *DescribeBrush(Button->GetStyle().Normal));
					}
					UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE DONOR   %s"), *Line);
				});
			}
			SpikeOut(Ar, FString::Printf(TEXT("DonorCheck %s: %d live checkbox(es); SPIKE DONOR lines in the log"), *Op, Found));
		}));

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GInject(
		TEXT("EasyDD.Dev.Inject"),
		TEXT("EasyDD.Dev.Inject <widget class name part> <panel name> [index] - S6: add a test button to a named panel of a live widget (no hook, this session only)."),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World, FOutputDevice& Ar)
		{
			if (Args.Num() < 2)
			{
				SpikeOut(Ar, TEXT("Usage: EasyDD.Dev.Inject <widget class name part> <panel name> [index]"));
				return;
			}
			for (UUserWidget* Widget : FindLiveWidgets(World, Args[0]))
			{
				UPanelWidget* Panel = Widget->WidgetTree ? Cast<UPanelWidget>(Widget->WidgetTree->FindWidget(FName(*Args[1]))) : nullptr;
				if (!Panel)
				{
					SpikeOut(Ar, FString::Printf(TEXT("%s: no panel named %s"), *Widget->GetName(), *Args[1]));
					continue;
				}
				UEasyDDSpikeButton* Button = CreateWidget<UEasyDDSpikeButton>(Widget, UEasyDDSpikeButton::StaticClass());
				if (Args.Num() >= 3)
				{
					Panel->InsertChildAt(FCString::Atoi(*Args[2]), Button);
				}
				else
				{
					Panel->AddChild(Button);
				}
				SpikeOut(Ar, FString::Printf(TEXT("%s: added the test button to %s (%s), now %d children"), *Widget->GetName(), *Args[1], *Panel->GetClass()->GetName(), Panel->GetChildrenCount()));
			}
		}));
}

#endif // EASYDD_DEV_SPIKE
