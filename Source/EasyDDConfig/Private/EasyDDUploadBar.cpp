#include "EasyDDUploadBar.h"

#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "EasyDDAutoUploadUI.h"
#include "EasyDDConfigLog.h"
#include "FGInventoryComponent.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace EasyDD::UploadBar::Detail
{
	const TCHAR* const PanelClassPath =
		TEXT("/Game/FactoryGame/Character/Player/CentralStorageInventory/BPW_CentralStorage_Inventory.BPW_CentralStorage_Inventory_C");

	// Widget names: the game's (variables in the panel, read in the 0.4.0 layout runs) and ours.
	const FName GridName(TEXT("mUploadInventory"));
	const FName ListName(TEXT("mStorageList"));
	const FName BackgroundName(TEXT("mUploadBG"));
	const FName DragFeedbackName(TEXT("mDragFeedback"));
	const FName BoxName(TEXT("EasyDD_UploadBox"));
	const FName ScrollName(TEXT("EasyDD_UploadScroll"));
	const FName SizerName(TEXT("EasyDD_UploadSizer"));
	const FName AutoBarName(TEXT("EasyDD_AutoUploadBar")); // same names as in EasyDDAutoUploadUI.cpp
	const FName PickerName(TEXT("EasyDD_AutoUploadPicker"));

	// Measured (dev.8 layout run): small slots are 44 px with rows 46 px apart; the grid adds 4 px on each side; the upload
	// progress strip is 12 px high along the bottom of the area. At most this many rows show before the box scrolls.
	constexpr float RowPitch = 46.f;
	constexpr float GridPadding = 8.f;
	constexpr float ProgressStrip = 12.f;
	constexpr float TopGap = 2.f;
	constexpr int32 MaxVisibleRows = 3;
	// The auto-upload bar sits between the depot list and the upload area.
	constexpr float AutoBarHeight = 34.f;
	// Columns of the wrapped grid. Left alone, the game picks them from the slot count (45 slots -> 6, 15 -> 3: the dev.15
	// server-client run showed 3 columns and half the bar empty). 6 full-size slots fit the 328 px bar (dev.10 run); the
	// grid's mOverrideWidth (int, -1 = the game's choice) sets them in wrap mode (dev.7 probe: 9 gave 9 columns, squeezed).
	constexpr int32 WrapColumns = 6;

	/** Keeps the edited panel class loaded, so the edit is never lost to a reload. */
	TStrongObjectPtr<UClass> GPanelClass;
	bool GInstallTried = false;

	FBoolProperty* LinearSizeProperty(const UClass* GridClass)
	{
		return FindFProperty<FBoolProperty>(GridClass, TEXT("mUseLinearSize"));
	}

	bool GColumnsFallbackLogged = false;

	/** The grid's GetWidth() (columns it lays out); 1 if it can't be called as a plain int getter (logged once). With 1 the
	 *  box is sized for up to 3 rows even when the grid needs fewer: empty space, never hidden slots. */
	int32 GridColumns(UUserWidget* Grid)
	{
		UFunction* Function = Grid->FindFunction(TEXT("GetWidth"));
		const FIntProperty* Result = Function ? CastField<FIntProperty>(Function->GetReturnProperty()) : nullptr;
		if (!Result || Function->NumParms != 1)
		{
			if (!GColumnsFallbackLogged)
			{
				GColumnsFallbackLogged = true;
				UE_LOG(LogEasyDDConfig, Warning, TEXT("Upload bar: the upload grid's GetWidth() is not the int getter this version knows; ")
					TEXT("the bar is sized as if each row held one slot (it may be taller than needed)"));
			}
			return 1;
		}
		uint8* Buffer = static_cast<uint8*>(FMemory_Alloca(FMath::Max<int32>(Function->ParmsSize, 1)));
		FMemory::Memzero(Buffer, Function->ParmsSize);
		Result->InitializeValue_InContainer(Buffer); // the parameter only (never the whole ParmsSize buffer as one struct)
		Grid->ProcessEvent(Function, Buffer);
		const int32 Columns = Result->GetPropertyValue_InContainer(Buffer);
		Result->DestroyValue_InContainer(Buffer);
		return FMath::Max(1, Columns);
	}

	UCanvasPanelSlot* CanvasSlotOf(UWidget* Widget)
	{
		return Widget ? Cast<UCanvasPanelSlot>(Widget->Slot) : nullptr;
	}

	void SetBottomOffset(UCanvasPanelSlot* Slot, float Value)
	{
		FMargin Offsets = Slot->GetOffsets();
		if (Offsets.Bottom != Value)
		{
			Offsets.Bottom = Value;
			Slot->SetOffsets(Offsets);
		}
	}
}

void EasyDD::UploadBar::InstallOnTemplate()
{
	using namespace Detail;
	// Like SML's own template hooks: never in the editor or a commandlet, where the template belongs to a saved asset.
	if (GInstallTried || IsRunningDedicatedServer() || GIsEditor || IsRunningCommandlet())
	{
		return;
	}
	GInstallTried = true;
#if EASYDD_DEV_SPIKE
	// Baseline runs: the depot panel exactly as the game builds it (is a Blueprint warning ours or the game's?).
	if (!FPlatformMisc::GetEnvironmentVariable(TEXT("EASYDD_DEV_NO_PANEL_EDIT")).IsEmpty())
	{
		UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE Upload bar: EASYDD_DEV_NO_PANEL_EDIT is set; the depot panel is left as the game builds it"));
		return;
	}
#endif

	UWidgetBlueprintGeneratedClass* PanelClass = Cast<UWidgetBlueprintGeneratedClass>(
		StaticLoadClass(UUserWidget::StaticClass(), nullptr, PanelClassPath));
	UWidgetTree* Tree = PanelClass ? PanelClass->GetWidgetTreeArchetype() : nullptr;
	UUserWidget* Grid = Tree ? Cast<UUserWidget>(Tree->FindWidget(GridName)) : nullptr;
	UCanvasPanel* Canvas = Grid ? Cast<UCanvasPanel>(Grid->GetParent()) : nullptr;
	FBoolProperty* LinearSize = Grid ? LinearSizeProperty(Grid->GetClass()) : nullptr;
	// Only the layout measured in the 0.4.0 runs is changed; anything else keeps the game's own bar.
	const bool bExpected = Canvas && LinearSize && CanvasSlotOf(Grid)
		&& CanvasSlotOf(Tree->FindWidget(ListName)) && CanvasSlotOf(Tree->FindWidget(BackgroundName)) && CanvasSlotOf(Tree->FindWidget(DragFeedbackName))
		&& !Tree->FindWidget(BoxName) && !Tree->FindWidget(SizerName) && !Tree->FindWidget(AutoBarName) && !Tree->FindWidget(PickerName);
	if (!bExpected)
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Upload bar: the depot panel's layout is not the one this version knows; extra upload slots ")
			TEXT("keep the game's one-line bar (they can be squeezed). Class %s, grid %s, canvas %s"),
			PanelClass ? TEXT("found") : TEXT("missing"), Grid ? TEXT("found") : TEXT("missing"), Canvas ? TEXT("found") : TEXT("missing"));
		return;
	}
	GPanelClass.Reset(PanelClass);

	// The box takes over the grid's canvas slot (same anchors and offsets), the scroll box sits in it, the grid in that.
	// Transient like SML's own template hooks; the panel copies the whole tree for each instance.
	USizeBox* Box = NewObject<USizeBox>(Tree, BoxName, RF_Transient);
	UScrollBox* Scroll = NewObject<UScrollBox>(Tree, ScrollName, RF_Transient);
	// Not hit-testable themselves (the grid's slots still are), so they never take a drop meant for the panel.
	Box->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	Scroll->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	// What UPanelWidget::ReplaceChildAt does (editor-only, so not in Shipping builds): the slot keeps its layout, new content.
	UPanelSlot* GridSlot = Grid->Slot;
	GridSlot->Content = Box;
	Box->Slot = GridSlot;
	Grid->Slot = nullptr; // its old slot now holds the box
	Box->AddChild(Scroll);
	Scroll->AddChild(Grid);
	LinearSize->SetPropertyValue_InContainer(Grid, false); // rows instead of one squeezed line
	if (const FIntProperty* OverrideWidth = FindFProperty<FIntProperty>(Grid->GetClass(), TEXT("mOverrideWidth")))
	{
		OverrideWidth->SetPropertyValue_InContainer(Grid, WrapColumns); // the bar's full width at any slot count
	}
	else
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Upload bar: the upload grid has no mOverrideWidth; the game picks its columns (with few slots the rows may be narrow)"));
	}

	UEasyDDUploadBarSizer* Sizer = NewObject<UEasyDDUploadBarSizer>(Tree, SizerName, RF_Transient);
	Sizer->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UCanvasPanelSlot* SizerSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(Sizer)))
	{
		SizerSlot->SetOffsets(FMargin(0.f, 0.f, 0.f, 0.f)); // no size: it only adjusts its siblings
	}

	// Auto-upload: the bar just above the upload area (placed by the sizer), the picker over the whole panel while open.
	UEasyDDAutoUploadBar* AutoBar = NewObject<UEasyDDAutoUploadBar>(Tree, AutoBarName, RF_Transient);
	if (UCanvasPanelSlot* BarSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(AutoBar)))
	{
		BarSlot->SetAnchors(FAnchors(0.f, 1.f, 1.f, 1.f));
		BarSlot->SetAlignment(FVector2D(0.f, 1.f));
		BarSlot->SetOffsets(FMargin(4.f, -64.f, 4.f, AutoBarHeight)); // stretched across; Top = position, Bottom = height
	}
	UEasyDDAutoUploadPicker* Picker = NewObject<UEasyDDAutoUploadPicker>(Tree, PickerName, RF_Transient);
	Picker->SetVisibility(ESlateVisibility::Collapsed);
	if (UCanvasPanelSlot* PickerSlot = Cast<UCanvasPanelSlot>(Canvas->AddChild(Picker)))
	{
		PickerSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
		PickerSlot->SetOffsets(FMargin(0.f));
		PickerSlot->SetZOrder(100);
	}
	UE_LOG(LogEasyDDConfig, Log, TEXT("Upload bar: the depot panel's upload slots wrap into rows of full-size slots and scroll after %d rows; ")
		TEXT("auto-upload bar and picker added"), MaxVisibleRows);
}

void UEasyDDUploadBarSizer::NativeConstruct()
{
	Super::NativeConstruct();
	bHaveVanilla = false;
	AppliedGrow = -1.f;
	AppliedBoxHeight = -1;
	KnownSlots = -1;
	using namespace EasyDD::UploadBar::Detail;
	const UWidgetTree* Tree = GetTypedOuter<UWidgetTree>();
	Box = Tree ? Tree->FindWidget(BoxName) : nullptr;
	Grid = Tree ? Cast<UUserWidget>(Tree->FindWidget(GridName)) : nullptr;
	ListSlot = Tree ? CanvasSlotOf(Tree->FindWidget(ListName)) : nullptr;
	BackgroundSlot = Tree ? CanvasSlotOf(Tree->FindWidget(BackgroundName)) : nullptr;
	DragSlot = Tree ? CanvasSlotOf(Tree->FindWidget(DragFeedbackName)) : nullptr;
	BoxSlot = CanvasSlotOf(Box.Get());
	AutoBarSlot = Tree ? CanvasSlotOf(Tree->FindWidget(AutoBarName)) : nullptr;
	InventoryProperty = Grid.IsValid() ? FindFProperty<FObjectPropertyBase>(Grid->GetClass(), TEXT("mInventoryComponent")) : nullptr;
	Update();
	if (!TickHandle.IsValid())
	{
		TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UEasyDDUploadBarSizer::OnTick), 0.2f);
	}
}

void UEasyDDUploadBarSizer::NativeDestruct()
{
	StopTicking();
	Super::NativeDestruct();
}

void UEasyDDUploadBarSizer::BeginDestroy()
{
	StopTicking();
	Super::BeginDestroy();
}

void UEasyDDUploadBarSizer::StopTicking()
{
	if (TickHandle.IsValid())
	{
		FTSTicker::RemoveTicker(TickHandle);
		TickHandle.Reset();
	}
}

bool UEasyDDUploadBarSizer::OnTick(float)
{
	Update();
	return true;
}

void UEasyDDUploadBarSizer::Update()
{
	using namespace EasyDD::UploadBar::Detail;
	UWidget* BoxWidget = Box.Get();
	UUserWidget* GridWidget = Grid.Get();
	UCanvasPanelSlot* ListPanelSlot = this->ListSlot.Get();
	UCanvasPanelSlot* BackgroundPanelSlot = this->BackgroundSlot.Get();
	UCanvasPanelSlot* DragPanelSlot = this->DragSlot.Get();
	UCanvasPanelSlot* BoxPanelSlot = this->BoxSlot.Get();
	UCanvasPanelSlot* AutoBarPanelSlot = this->AutoBarSlot.Get();
	if (!BoxWidget || !GridWidget || !ListPanelSlot || !BackgroundPanelSlot || !DragPanelSlot || !BoxPanelSlot)
	{
		return; // a copy without our template edit (checked at install); leave it as the game made it
	}
	if (!bHaveVanilla)
	{
		VanillaListBottom = ListPanelSlot->GetOffsets().Bottom;
		VanillaBackground = BackgroundPanelSlot->GetOffsets().Bottom;
		VanillaDragFeedback = DragPanelSlot->GetOffsets().Bottom;
		VanillaBoxOffsets = BoxPanelSlot->GetOffsets();
		bHaveVanilla = true;
	}

	// The panel shows a "drop items here" box instead of the slots while nothing is queued; keep the game's size then.
	const ESlateVisibility GridVisibility = GridWidget->GetVisibility();
	const bool bShown = GridVisibility != ESlateVisibility::Collapsed && GridVisibility != ESlateVisibility::Hidden;
	const ESlateVisibility BoxVisibility = bShown ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed;
	if (BoxWidget->GetVisibility() != BoxVisibility)
	{
		BoxWidget->SetVisibility(BoxVisibility);
	}

	const UFGInventoryComponent* Inventory = InventoryProperty
		? Cast<UFGInventoryComponent>(InventoryProperty->GetObjectPropertyValue_InContainer(GridWidget)) : nullptr;
	const int32 Slots = Inventory ? Inventory->GetSizeLinear() : 0;
	if (Slots != KnownSlots)
	{
		KnownSlots = Slots;
		KnownColumns = GridColumns(GridWidget);
	}
	const int32 Rows = FMath::DivideAndRoundUp(FMath::Max(Slots, 1), KnownColumns);
	const int32 VisibleRows = FMath::Clamp(Rows, 1, MaxVisibleRows);
	const int32 BoxHeight = (bShown && Rows > 1) ? static_cast<int32>(VisibleRows * RowPitch + GridPadding) : 0;
	const float Grow = BoxHeight > 0 ? FMath::Max(0.f, BoxHeight + ProgressStrip + TopGap - VanillaBackground) : 0.f;
	if (Grow == AppliedGrow && BoxHeight == AppliedBoxHeight)
	{
		return;
	}
	AppliedGrow = Grow;
	AppliedBoxHeight = BoxHeight;

	// The list ends where the taller area begins; the background and drag highlight grow upward from the bottom edge.
	SetBottomOffset(ListPanelSlot, VanillaListBottom + Grow + (AutoBarPanelSlot ? AutoBarHeight : 0.f));
	if (AutoBarPanelSlot)
	{
		FMargin BarOffsets = AutoBarPanelSlot->GetOffsets();
		BarOffsets.Top = -(VanillaBackground + Grow); // alignment Y 1: its lower edge meets the upload area
		AutoBarPanelSlot->SetOffsets(BarOffsets);
	}
	SetBottomOffset(BackgroundPanelSlot, VanillaBackground + Grow);
	SetBottomOffset(DragPanelSlot, VanillaDragFeedback + Grow);
	if (BoxHeight > 0)
	{
		// Pinned to the bottom: Bottom is the height; keep the box's lower edge just above the progress strip.
		const float Alignment = static_cast<float>(BoxPanelSlot->GetAlignment().Y);
		FMargin Offsets = VanillaBoxOffsets;
		Offsets.Bottom = static_cast<float>(BoxHeight);
		Offsets.Top = -ProgressStrip - (1.f - Alignment) * BoxHeight;
		BoxPanelSlot->SetOffsets(Offsets);
	}
	else
	{
		BoxPanelSlot->SetOffsets(VanillaBoxOffsets);
	}
}
