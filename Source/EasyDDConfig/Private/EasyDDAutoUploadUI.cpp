#include "EasyDDAutoUploadUI.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CheckBox.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/ListViewBase.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Containers/Ticker.h"
#include "Engine/LocalPlayer.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Application/SlateUser.h"
#include "Slate/SObjectWidget.h"
#include "EasyDDConfigLog.h"
#include "EasyDDConfigRCO.h"
#include "EasyDDConfigSubsystem.h"
#include "EasyDDItemCategories.h"
#include "FGCentralStorageSubsystem.h"
#include "FGInventoryComponent.h"
#include "FGBlueprintFunctionLibrary.h"
#include "FGPlayerController.h"
#include "Resources/FGConsumableDescriptor.h"
#include "Resources/FGEquipmentDescriptor.h"
#include "Resources/FGItemDescriptor.h"
#include "EasyDDInventory.h"
#include "FGCharacterPlayer.h"
#include "FGFactoryColoringTypes.h"
#include "FGPlayerCustomizationDesc.h"
#include "FGRecipe.h"
#include "FGRecipeManager.h"
#include "FGSchematic.h"
#include "FGSchematicManager.h"
#include "ItemAmount.h"
#include "Resources/FGAnyUndefinedDescriptor.h"
#include "Resources/FGBuildDescriptor.h"
#include "Resources/FGNoneDescriptor.h"
#include "Resources/FGOverflowDescriptor.h"
#include "Resources/FGVisualizationModeDescriptor.h"
#include "Resources/FGWildCardDescriptor.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "EasyDDAutoUpload"

namespace EasyDD::AutoUploadUI::Detail
{
	// The panel's "Take from inventory before Depot" row: its text and button lend their font and style to ours.
	const FName DonorTextName(TEXT("mGrabFromCentralStroageText")); // sic, the game's name
	const FName DonorButtonName(TEXT("mGrabFromCentralStorageButton"));
	const FName DonorCheckboxName(TEXT("mGrabFromCenralStorage")); // sic
	const FName DepotListName(TEXT("mStorageList"));
	const FName PickerName(TEXT("EasyDD_AutoUploadPicker"));
	const FName BarName(TEXT("EasyDD_AutoUploadBar"));

	/** The bar's check box size (the game's own is 32 with 4 padding, too tall for the 34 px bar) and its mark's inset. */
	constexpr float CheckBoxSize = 22.f;
	constexpr float CheckMarkPadding = 4.f;

	const FLinearColor Accent(0.98f, 0.58f, 0.24f, 1.f);
	const FLinearColor Dim(1.f, 1.f, 1.f, 0.6f);
	bool GStyleLogged = false;

	/** The depot panel's widget tree: the outer of our widgets (their own trees are inside them). */
	const UWidgetTree* PanelTree(const UUserWidget* Widget)
	{
		return Widget ? Widget->GetTypedOuter<UWidgetTree>() : nullptr;
	}

	/** dev.23 input probes (spike builds only): which keys the trace lines cover. */
	bool IsTracedKey(const FKey& Key)
	{
		return Key.IsGamepadKey() || Key == EKeys::Escape;
	}

	/** The end of a focus path in short form: the Slate type, its tag, and the nearest UMG user widget around it. */
	FString DescribeLeaf(const FWidgetPath& Path)
	{
		if (!Path.IsValid())
		{
			return TEXT("(no path)");
		}
		const TSharedRef<SWidget> Leaf = Path.GetLastWidget();
		FString Owner = TEXT("none");
		for (int32 Index = Path.Widgets.Num() - 1; Index >= 0; --Index)
		{
			const TSharedRef<SWidget> Slate = Path.Widgets[Index].Widget;
			if (Slate->GetType() == FName(TEXT("SObjectWidget")))
			{
				const UUserWidget* User = StaticCastSharedRef<SObjectWidget>(Slate)->GetWidgetObject();
				Owner = User ? FString::Printf(TEXT("%s:%s"), *User->GetName(), *User->GetClass()->GetName()) : TEXT("null");
				break;
			}
		}
		return FString::Printf(TEXT("%s[%s] in %s"), *Leaf->GetTypeAsString(), *Leaf->GetTag().ToString(), *Owner);
	}

	void TraceKey(const TCHAR* Where, const TCHAR* What, const FKeyEvent& Event, const UEasyDDAutoUploadPicker* Picker, const TCHAR* Result)
	{
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
		if (Picker && Picker->GetCachedWidget().IsValid() && IsTracedKey(Event.GetKey()))
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE KEYS f%llu %s %s %s%s (picker %s): %s"), GFrameCounter, Where, What, *Event.GetKey().ToString(),
				Event.IsRepeat() ? TEXT(" repeat") : TEXT(""), Picker->IsOpen() ? TEXT("open") : TEXT("closed"), Result);
		}
#endif
	}

	void TraceFocus(const TCHAR* Who, const FWidgetPath& NewPath)
	{
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
		UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE FOCUS f%llu %s: focus now %s"), GFrameCounter, Who, *DescribeLeaf(NewPath));
#endif
	}

	/** The player's focus (their Slate user, so a gamepad's focus too); plain keyboard focus without an owning player. */
	void GiveFocus(UWidget* Widget, APlayerController* Player)
	{
		if (!Widget)
		{
			return;
		}
		if (Player)
		{
			Widget->SetUserFocus(Player);
		}
		else
		{
			Widget->SetKeyboardFocus();
		}
	}

	/** The focus ring: a white band (RingWidth) with a thin dark edge on both sides, so it shows on dark panels and on
	 *  the orange of picked items alike. */
	constexpr float RingWidth = 4.f;
	constexpr float RingEdge = 1.f;

	UImage* MakeOutline(UWidgetTree* Tree, const FLinearColor& Color, const float Width)
	{
		UImage* Outline = Tree->ConstructWidget<UImage>();
		FSlateBrush Brush;
		Brush.DrawAs = ESlateBrushDrawType::RoundedBox;
		Brush.TintColor = FSlateColor(FLinearColor::Transparent); // no fill, only the outline
		Brush.OutlineSettings = FSlateBrushOutlineSettings(4.f, FSlateColor(Color), Width);
		Outline->SetBrush(Brush);
		return Outline;
	}

	/**
	 * A ring drawn over a control while it has the player's focus in gamepad UI. The game's button styles show no
	 * keyboard/gamepad focus, so without it a pad user cannot see where they are (pad_sp chain 03c screenshots). Made
	 * bolder for 0.4.0 dev.22 (the 2 px ring of dev.21 was easy to miss next to picked items).
	 */
	UWidget* MakeFocusRing(UWidgetTree* Tree)
	{
		UOverlay* Ring = Tree->ConstructWidget<UOverlay>();
		const TPair<UImage*, float> Parts[] = {
			{MakeOutline(Tree, FLinearColor(0.f, 0.f, 0.f, 0.85f), RingWidth + 2.f * RingEdge), 0.f},
			{MakeOutline(Tree, FLinearColor::White, RingWidth), RingEdge}};
		for (const TPair<UImage*, float>& Part : Parts)
		{
			UOverlaySlot* PartSlot = Ring->AddChildToOverlay(Part.Key);
			PartSlot->SetHorizontalAlignment(HAlign_Fill);
			PartSlot->SetVerticalAlignment(VAlign_Fill);
			PartSlot->SetPadding(FMargin(Part.Value));
		}
		Ring->SetVisibility(ESlateVisibility::Collapsed);
		return Ring;
	}

	/** Makes Content the button's content with a focus ring over it (reaching out over the button's padding, so the band
	 *  sits around the text, not on it); returns the ring. */
	UWidget* SetButtonContent(UWidgetTree* Tree, UButton* Button, UWidget* Content)
	{
		UOverlay* Stack = Tree->ConstructWidget<UOverlay>();
		UOverlaySlot* ContentSlot = Stack->AddChildToOverlay(Content);
		ContentSlot->SetHorizontalAlignment(HAlign_Fill);
		ContentSlot->SetVerticalAlignment(VAlign_Fill);
		UWidget* Ring = MakeFocusRing(Tree);
		UOverlaySlot* RingSlot = Stack->AddChildToOverlay(Ring);
		RingSlot->SetHorizontalAlignment(HAlign_Fill);
		RingSlot->SetVerticalAlignment(VAlign_Fill);
		RingSlot->SetPadding(FMargin(-9.f, -6.f));
		Button->AddChild(Stack);
		return Ring;
	}

	/** Shows each ring whose control is in the new focus path, in gamepad UI only (a mouse user's click focuses too). */
	void UpdateFocusRings(const UUserWidget* Owner, const TArray<TPair<TWeakObjectPtr<UWidget>, TWeakObjectPtr<UWidget>>>& Rings, const FWidgetPath& NewPath)
	{
		const bool bPad = UFGBlueprintFunctionLibrary::ShouldShowGamepadUI(Owner);
		for (const TPair<TWeakObjectPtr<UWidget>, TWeakObjectPtr<UWidget>>& Entry : Rings)
		{
			const UWidget* Target = Entry.Key.Get();
			UWidget* Ring = Entry.Value.Get();
			if (!Target || !Ring)
			{
				continue;
			}
			const TSharedPtr<SWidget> Slate = Target->GetCachedWidget();
			const bool bShow = bPad && Slate.IsValid() && NewPath.ContainsWidget(Slate.Get());
			Ring->SetVisibility(bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
		}
	}

	const UTextBlock* DonorText(const UUserWidget* Widget)
	{
		const UWidgetTree* Tree = PanelTree(Widget);
		return Tree ? Cast<UTextBlock>(Tree->FindWidget(DonorTextName)) : nullptr;
	}

	const UButton* DonorButton(const UUserWidget* Widget)
	{
		const UWidgetTree* Tree = PanelTree(Widget);
		return Tree ? Cast<UButton>(Tree->FindWidget(DonorButtonName)) : nullptr;
	}

	/**
	 * The look of the panel's own checkbox (BPW_OptionsCheckbox_C, which has no UCheckBox inside). Read from the 0.4.0 dev.12
	 * dump: a background image that switches between its mUnchecked and mChecked brushes, and an mCheck image (the FICSIT
	 * check mark) on top while checked.
	 */
	struct FDonorCheckLook
	{
		FSlateBrush Unchecked;
		FSlateBrush Checked;
		FSlateBrush Mark;
		/** The mark's own colour (dark grey; the brush itself is white). Measured in the dev.14 run: without it the mark
		 *  is white on the white checked fill and the ticked box looks empty. */
		FLinearColor MarkColor = FLinearColor::White;
	};

	bool ReadDonorCheckLook(const UUserWidget* Widget, FDonorCheckLook& Out)
	{
		const UWidgetTree* Tree = PanelTree(Widget);
		const UUserWidget* Donor = Tree ? Cast<UUserWidget>(Tree->FindWidget(DonorCheckboxName)) : nullptr;
		if (!Donor)
		{
			return false;
		}
		auto ReadBrush = [Donor](const TCHAR* Name, FSlateBrush& Brush)
		{
			const FStructProperty* Property = FindFProperty<FStructProperty>(Donor->GetClass(), Name);
			if (!Property || Property->Struct != FSlateBrush::StaticStruct())
			{
				return false;
			}
			Brush = *Property->ContainerPtrToValuePtr<FSlateBrush>(Donor);
			return true;
		};
		const FObjectPropertyBase* MarkProperty = FindFProperty<FObjectPropertyBase>(Donor->GetClass(), TEXT("mCheck"));
		const UImage* Mark = MarkProperty ? Cast<UImage>(MarkProperty->GetObjectPropertyValue_InContainer(Donor)) : nullptr;
		if (!Mark || !ReadBrush(TEXT("mUnchecked"), Out.Unchecked) || !ReadBrush(TEXT("mChecked"), Out.Checked))
		{
			return false;
		}
		Out.Mark = Mark->GetBrush();
		Out.MarkColor = Mark->GetColorAndOpacity();
		return true;
	}

	void LogStylesOnce(const UUserWidget* Widget)
	{
		if (!GStyleLogged)
		{
			GStyleLogged = true;
			FDonorCheckLook Look;
			UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload UI: style from the panel: text %s, button %s, checkbox %s"),
				DonorText(Widget) ? TEXT("yes") : TEXT("no (engine default)"), DonorButton(Widget) ? TEXT("yes") : TEXT("no (engine default)"),
				ReadDonorCheckLook(Widget, Look) ? TEXT("yes") : TEXT("no (engine default)"));
		}
	}

	UEasyDDConfigRCO* RcoFor(const UUserWidget* Widget)
	{
		AFGPlayerController* Controller = Widget ? Cast<AFGPlayerController>(Widget->GetOwningPlayer()) : nullptr;
		return Controller ? Cast<UEasyDDConfigRCO>(Controller->GetRemoteCallObjectOfClass(UEasyDDConfigRCO::StaticClass())) : nullptr;
	}

	/** Not something that sits in an inventory: fluids, buildings, decor and vehicles (build descriptors), paint and player
	 *  customizations, and the splitter's rule entries (Any, None, Overflow, wildcard, visualization modes). */
	bool IsInventoryItemClass(UClass* Class)
	{
		// Recipes bring fluids in, and the depot's own check accepts them (Water was in the list up to dev.28).
		const EResourceForm Form = UFGItemDescriptor::GetForm(Class);
		if (Form == EResourceForm::RF_LIQUID || Form == EResourceForm::RF_GAS)
		{
			return false;
		}
		for (const UClass* Excluded : {UFGBuildDescriptor::StaticClass(), UFGFactoryCustomizationDescriptor::StaticClass(),
			UFGPlayerCustomizationDesc::StaticClass(), UFGAnyUndefinedDescriptor::StaticClass(), UFGNoneDescriptor::StaticClass(),
			UFGOverflowDescriptor::StaticClass(), UFGWildCardDescriptor::StaticClass(), UFGVisualizationModeDescriptor::StaticClass()})
		{
			if (Class->IsChildOf(Excluded))
			{
				return false;
			}
		}
		return true;
	}

	/** Equipment that is not a consumable never moves in "everything except" mode (see EasyDD::Items::IsAlwaysProtected). */
	bool IsLockedInExceptMode(const UClass* Item)
	{
		return Item && Item->IsChildOf(UFGEquipmentDescriptor::StaticClass()) && !Item->IsChildOf(UFGConsumableDescriptor::StaticClass());
	}

	/** Shown = picked items that have a tile; the rest are on the list but not shown (equipment the player doesn't have yet). */
	FText PickedCount(int32 Total, int32 Shown)
	{
		if (Total >= FEasyDDAutoUploadSettings::MaxListEntries)
		{
			return FText::Format(LOCTEXT("PickedFull", "{0} items picked (list full)"), Total);
		}
		return Total > Shown
			? FText::Format(LOCTEXT("PickedHidden", "{0} {0}|plural(one=item,other=items) picked, plus {1} you don't have yet"), Shown, Total - Shown)
			: FText::Format(LOCTEXT("PickedCount", "{0} {0}|plural(one=item,other=items) picked"), Total);
	}

	/** True if the picker's copy differs from what the server has: mode, on/off, or either list (order doesn't matter). */
	bool Differs(const FEasyDDAutoUploadSettings& A, const FEasyDDAutoUploadSettings& B)
	{
		if (A.bEnabled != B.bEnabled || A.Mode != B.Mode)
		{
			return true;
		}
		for (const EEasyDDAutoUploadList List : {EEasyDDAutoUploadList::Auto, EEasyDDAutoUploadList::Never})
		{
			const TSet<TSubclassOf<UFGItemDescriptor>> SetA(A.List(List));
			const TSet<TSubclassOf<UFGItemDescriptor>> SetB(B.List(List));
			if (SetA.Num() != SetB.Num() || !SetA.Includes(SetB))
			{
				return true;
			}
		}
		return false;
	}
}

// ---------------------------------------------------------------------------------------------------------------- bar

bool UEasyDDAutoUploadBar::Initialize()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	const bool bResult = Super::Initialize();
	if (!WidgetTree || WidgetTree->RootWidget)
	{
		return bResult;
	}
	UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
	WidgetTree->RootWidget = Row;

	// The bar's and the picker's controls have fixed names so tests can address them (widget:<Name>/<Child>).
	ToggleButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("ToggleButton"));
	UHorizontalBox* ToggleRow = WidgetTree->ConstructWidget<UHorizontalBox>();
	// The check box: the game's look (two images, styled in NativeConstruct) or, if the panel has no checkbox to copy,
	// an engine checkbox. Not hit-testable either way: the whole row is the button.
	USizeBox* CheckSize = WidgetTree->ConstructWidget<USizeBox>();
	CheckSize->SetWidthOverride(CheckBoxSize);
	CheckSize->SetHeightOverride(CheckBoxSize);
	CheckSize->SetVisibility(ESlateVisibility::HitTestInvisible);
	UOverlay* CheckOverlay = WidgetTree->ConstructWidget<UOverlay>();
	CheckSize->AddChild(CheckOverlay);
	CheckBox = WidgetTree->ConstructWidget<UCheckBox>();
	CheckBackground = WidgetTree->ConstructWidget<UImage>();
	CheckMark = WidgetTree->ConstructWidget<UImage>();
	for (UWidget* Part : {static_cast<UWidget*>(CheckBox.Get()), static_cast<UWidget*>(CheckBackground.Get()), static_cast<UWidget*>(CheckMark.Get())})
	{
		UOverlaySlot* PartSlot = CheckOverlay->AddChildToOverlay(Part);
		PartSlot->SetHorizontalAlignment(HAlign_Fill);
		PartSlot->SetVerticalAlignment(VAlign_Fill);
		if (Part == CheckMark.Get())
		{
			PartSlot->SetPadding(FMargin(CheckMarkPadding));
		}
	}
	CheckBackground->SetVisibility(ESlateVisibility::Collapsed);
	CheckMark->SetVisibility(ESlateVisibility::Collapsed);
	ToggleRow->AddChildToHorizontalBox(CheckSize)->SetVerticalAlignment(VAlign_Center);
	Label = WidgetTree->ConstructWidget<UTextBlock>();
	Label->SetText(LOCTEXT("BarLabel", "Auto-upload"));
	UHorizontalBoxSlot* LabelSlot = ToggleRow->AddChildToHorizontalBox(Label);
	LabelSlot->SetVerticalAlignment(VAlign_Center);
	LabelSlot->SetPadding(FMargin(6.f, 0.f, 0.f, 0.f));
	FocusRings.Emplace(ToggleButton.Get(), SetButtonContent(WidgetTree, ToggleButton, ToggleRow));
	ToggleButton->SetToolTipText(LOCTEXT("BarToggleTip", "Turn auto-upload on or off for you. Edit... chooses which items go."));
	Row->AddChildToHorizontalBox(ToggleButton)->SetVerticalAlignment(VAlign_Fill);

	SummaryText = WidgetTree->ConstructWidget<UTextBlock>();
	SummaryText->SetVisibility(ESlateVisibility::Visible); // hit-testable, so its tooltip (the full sentence) shows
	UHorizontalBoxSlot* SummarySlot = Row->AddChildToHorizontalBox(SummaryText);
	SummarySlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	SummarySlot->SetVerticalAlignment(VAlign_Center);
	SummarySlot->SetPadding(FMargin(10.f, 0.f, 6.f, 0.f));

	EditButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("EditButton"));
	EditText = WidgetTree->ConstructWidget<UTextBlock>();
	EditText->SetText(LOCTEXT("BarEdit", "Edit..."));
	FocusRings.Emplace(EditButton.Get(), SetButtonContent(WidgetTree, EditButton, EditText));
	EditButton->SetToolTipText(LOCTEXT("BarEditTip", "Choose which items auto-upload"));
	Row->AddChildToHorizontalBox(EditButton)->SetVerticalAlignment(VAlign_Fill);

	ToggleButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadBar::OnToggleClicked);
	EditButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadBar::OnEditClicked);
	return bResult;
}

void UEasyDDAutoUploadBar::NativeConstruct()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	Super::NativeConstruct();
	// Styles come from the panel this bar sits in (only known once it is part of it).
	LogStylesOnce(this);
	if (const UButton* Donor = DonorButton(this))
	{
		ToggleButton->SetStyle(Donor->GetStyle());
		EditButton->SetStyle(Donor->GetStyle());
	}
	TryGameCheckLook();
	if (const UTextBlock* Donor = DonorText(this))
	{
		for (UTextBlock* Text : {Label.Get(), EditText.Get(), SummaryText.Get()})
		{
			Text->SetFont(Donor->GetFont());
			Text->SetColorAndOpacity(Donor->GetColorAndOpacity());
		}
	}
	SummaryText->SetColorAndOpacity(FSlateColor(Dim));
	bRequestedState = false;
	ShownStackLimit = 0; // the panel was just built: its list has the current limits
	Refresh();
	RefreshDepotList();
	InstallPadKey();
	if (!TickHandle.IsValid())
	{
		TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UEasyDDAutoUploadBar::OnTick), 0.5f);
	}
}

/**
 * Gamepad Y opens the picker from anywhere in the depot panel: Down in the long depot list never reaches the bar under it.
 * It is one of the panel's own UFGUserWidget keybindings, so the game's hint bar shows "Y Auto-upload" and the game's
 * own key handling runs it. How the game treats it (1.2.5.1, read from the disassembly, 2026-12-04):
 * - UFGUserWidget::NativeConstruct appends the class default Keybindings to the private AllKeybindings, the list the
 *   key handling and hints use (it never resets it); NativeDestruct empties it; OverwriteKeybindings replaces it. So
 *   each panel build starts empty and this bar, a subobject of the panel's widget tree (same lifetime, never replaced),
 *   adds its entry again from its own NativeConstruct, whatever the construct order.
 * - AddChildKeybindings(Child) copies the child's AllKeybindings into the parent's, each with DelegateWidget = Child,
 *   skipping any whose Key and Variant the parent's list already has.
 * - CallKeybindingDelegate finds the callback by name on DelegateWidget (else on the widget itself): FEventReply().
 * - IsFocusWidgetForKeybindFound looks FocusWidget up by name in the evaluating widget's tree; it counts when it is in
 *   the focus path or, with UseFocusWidgetVisibility, really visible. Not found logs a warning on every check.
 * So the binding goes into this bar's list only for the AddChildKeybindings call and is cleared again: evaluated by the
 * panel, FocusWidget (this bar, by name) is in its tree, and while the picker is open the bar is hidden, so Y and its
 * hint are off then. If the panel ever binds Y itself, ours is left out (logged once).
 */
void UEasyDDAutoUploadBar::InstallPadKey()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	const UWidgetTree* Tree = PanelTree(this);
	UFGUserWidget* Panel = Tree ? Cast<UFGUserWidget>(Tree->GetOuter()) : nullptr;
	if (!Panel)
	{
		return;
	}
	static bool bLogged = false;
	const FKey PadKey = EKeys::Gamepad_FaceButton_Top;
	const UFGUserWidget* PanelDefaults = GetDefault<UFGUserWidget>(Panel->GetClass());
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	if (!bLogged)
	{
		for (const FFGKeybinding& Existing : PanelDefaults->Keybindings)
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE PadKey: panel binds %s%s%s variant %d hint '%s' callback %s focus %s eval %d"),
				*Existing.Key.ToString(), Existing.ComboKey.IsValid() ? TEXT(" + ") : TEXT(""), Existing.ComboKey.IsValid() ? *Existing.ComboKey.ToString() : TEXT(""),
				static_cast<int32>(Existing.Variant), *Existing.HintText.ToString(), *Existing.Callback.ToString(),
				*Existing.FocusWidget.GetFName().ToString(), Existing.EvaluationMethod);
		}
	}
#endif
	for (const FFGKeybinding& Existing : PanelDefaults->Keybindings)
	{
		if (Existing.Key == PadKey)
		{
			UE_CLOG(!bLogged, LogEasyDDConfig, Warning, TEXT("Auto-upload UI: the depot panel binds %s itself ('%s'); no gamepad shortcut to the picker"),
				*PadKey.ToString(), *Existing.HintText.ToString());
			bLogged = true;
			return;
		}
	}
	// FFGWidgetChild's name is private (a UPROPERTY, so reflection reaches it).
	static const UScriptStruct* ChildStruct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/FactoryGame.FGWidgetChild"));
	const FNameProperty* NameProperty = ChildStruct ? FindFProperty<FNameProperty>(ChildStruct, TEXT("WidgetName")) : nullptr;
	if (!NameProperty)
	{
		UE_CLOG(!bLogged, LogEasyDDConfig, Warning, TEXT("Auto-upload UI: FGWidgetChild.WidgetName not found; no gamepad shortcut to the picker"));
		bLogged = true;
		return;
	}
	FFGKeybinding Binding;
	Binding.Key = PadKey;
	Binding.HintText = LOCTEXT("PadKeyHint", "Auto-upload");
	// No HintTag: the hint bar shows only hints whose tag equals its own (UFGButtonHintBar::HandleKeyHintListUpdated), and
	// the inventory's bar has none. With a tag of our own the key worked but its hint never showed (dev.22 to dev.24).
	Binding.Callback = GET_FUNCTION_NAME_CHECKED(UEasyDDAutoUploadBar, OnPadEditKey);
	Binding.EvaluationMethod = static_cast<int32>(EKeybindingEvaluationMethod::UseFocusWidgetVisibility);
	NameProperty->SetPropertyValue_InContainer(&Binding.FocusWidget, GetFName());
	OverwriteKeybindings(TArray<FFGKeybinding>{Binding});
	Panel->AddChildKeybindings(this); // a second call (the bar built again) is skipped: same key and variant
	OverwriteKeybindings(TArray<FFGKeybinding>());
	UE_CLOG(!bLogged, LogEasyDDConfig, Log, TEXT("Auto-upload UI: %s in the depot panel opens the picker"), *PadKey.ToString());
	bLogged = true;
}

FEventReply UEasyDDAutoUploadBar::OnPadEditKey()
{
	const UWidgetTree* Tree = EasyDD::AutoUploadUI::Detail::PanelTree(this);
	UEasyDDAutoUploadPicker* Picker = Tree ? Cast<UEasyDDAutoUploadPicker>(Tree->FindWidget(EasyDD::AutoUploadUI::Detail::PickerName)) : nullptr;
	if (!Picker || Picker->IsOpen() || !EditButton || !EditButton->GetIsEnabled())
	{
		return FEventReply(false);
	}
	Picker->Open();
	return FEventReply(Picker->IsOpen());
}

void UEasyDDAutoUploadBar::NativeDestruct()
{
	StopTicking();
	Super::NativeDestruct();
}

void UEasyDDAutoUploadBar::BeginDestroy()
{
	StopTicking();
	Super::BeginDestroy();
}

void UEasyDDAutoUploadBar::StopTicking()
{
	if (TickHandle.IsValid())
	{
		FTSTicker::RemoveTicker(TickHandle);
		TickHandle.Reset();
	}
	if (UEasyDDConfigRCO* Rco = BoundRco.Get())
	{
		Rco->OnAutoUploadState.Remove(StateHandle);
	}
	BoundRco.Reset();
	StateHandle.Reset();
}

bool UEasyDDAutoUploadBar::OnTick(float)
{
	Refresh(); // also picks up the host switch (replicated) and the RCO arriving after a join
	RefreshDepotList();
	return true;
}

/**
 * The game's depot list reads each item's limit when it makes the row, and nothing tells it that the limit changed. Without
 * this, a stack limit changed while the inventory is open (by the host, or an admin) shows only after reopening it.
 * Watches the value the rows are made from. The unlock subsystem's total is no substitute on a joined player: it leaves
 * out the research bonus there, and it can change before the depot's own value has arrived.
 */
void UEasyDDAutoUploadBar::RefreshDepotList()
{
	const int32 Limit = AEasyDDConfigSubsystem::GetDepotStackLimit(GetWorld());
	if (Limit <= 0 || Limit == ShownStackLimit)
	{
		return;
	}
	const bool bFirst = ShownStackLimit == 0;
	ShownStackLimit = Limit;
	const UWidgetTree* Tree = EasyDD::AutoUploadUI::Detail::PanelTree(this);
	UListViewBase* List = Tree && !bFirst ? Cast<UListViewBase>(Tree->FindWidget(EasyDD::AutoUploadUI::Detail::DepotListName)) : nullptr;
	if (List)
	{
		List->RegenerateAllEntries();
		UE_LOG(LogEasyDDConfig, Log, TEXT("Depot list redrawn: the limit is now %d stack(s) per item"), Limit);
	}
}

UEasyDDConfigRCO* UEasyDDAutoUploadBar::GetRco() const
{
	return EasyDD::AutoUploadUI::Detail::RcoFor(this);
}

bool UEasyDDAutoUploadBar::IsAllowedByHost() const
{
	const AEasyDDConfigSubsystem* Subsystem = AEasyDDConfigSubsystem::Get(GetWorld());
	return !Subsystem || Subsystem->IsAutoUploadAllowed();
}

void UEasyDDAutoUploadBar::Refresh()
{
	if (!SummaryText)
	{
		return;
	}
	TryGameCheckLook();
	UEasyDDConfigRCO* Rco = GetRco();
	if (Rco && BoundRco.Get() != Rco)
	{
		if (UEasyDDConfigRCO* Old = BoundRco.Get())
		{
			Old->OnAutoUploadState.Remove(StateHandle);
		}
		StateHandle = Rco->OnAutoUploadState.AddUObject(this, &UEasyDDAutoUploadBar::Refresh);
		BoundRco = Rco;
	}
	if (!Rco || !Rco->HasAutoUploadState())
	{
		if (Rco && !bRequestedState)
		{
			bRequestedState = true;
			Rco->Server_RequestAutoUploadState();
		}
		SetChecked(false);
		ToggleButton->SetIsEnabled(false);
		EditButton->SetIsEnabled(false);
		SummaryText->SetText(LOCTEXT("BarWaiting", "..."));
		return;
	}
	const FEasyDDAutoUploadSettings& Settings = Rco->GetAutoUploadSettings();
	const bool bHost = IsAllowedByHost();
	SetChecked(Settings.bEnabled && bHost);
	ToggleButton->SetIsEnabled(bHost);
	EditButton->SetIsEnabled(true);
	// Short on the bar (the long forms were cut off by Edit... in the dev.11 screenshots); the full sentence as a tooltip.
	FText Summary;
	FText Detail;
	if (!bHost)
	{
		Summary = LOCTEXT("BarHostOff", "Off (host)");
		Detail = LOCTEXT("BarHostOffTip", "The host or server has turned auto-upload off for everyone.");
	}
	else if (!Settings.bEnabled)
	{
		Summary = LOCTEXT("BarOff", "Off");
		Detail = LOCTEXT("BarOffTip", "Auto-upload is off. Tick the box to turn it on.");
	}
	else if (Settings.Mode == EEasyDDAutoUploadMode::OnlyListed)
	{
		const int32 Count = Settings.AutoUpload.Num();
		Summary = Count == 0 ? LOCTEXT("BarOnlyNone", "Nothing picked")
			: FText::Format(LOCTEXT("BarOnly", "Only {0} {0}|plural(one=item,other=items)"), Count);
		Detail = Count == 0 ? LOCTEXT("BarOnlyNoneTip", "Auto-upload is on, but no items are picked yet. Use Edit... to pick some.")
			: FText::Format(LOCTEXT("BarOnlyTip", "Only the {0} {0}|plural(one=item,other=items) you picked go to your upload slots by themselves."), Count);
	}
	else
	{
		const int32 Count = Settings.NeverUpload.Num();
		Summary = FText::Format(LOCTEXT("BarExcept", "All but {0} {0}|plural(one=item,other=items)"), Count);
		Detail = FText::Format(LOCTEXT("BarExceptTip", "Everything goes to your upload slots by itself, except the {0} {0}|plural(one=item,other=items) you picked and the equipment you carry."), Count);
	}
	SummaryText->SetText(Summary);
	SummaryText->SetToolTipText(Detail);
}

FText UEasyDDAutoUploadBar::GetSummary() const
{
	return SummaryText ? SummaryText->GetText() : FText::GetEmpty();
}

void UEasyDDAutoUploadBar::Toggle()
{
	UEasyDDConfigRCO* Rco = GetRco();
	if (!Rco || !Rco->HasAutoUploadState() || !IsAllowedByHost())
	{
		return;
	}
	FEasyDDAutoUploadSettings Wanted = Rco->GetAutoUploadSettings();
	Wanted.bEnabled = !Wanted.bEnabled;
	if (Rco->SendAutoUploadSettings(Wanted))
	{
		SetChecked(Wanted.bEnabled); // the server's answer redraws the rest
	}
}

void UEasyDDAutoUploadBar::TryGameCheckLook()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	FDonorCheckLook Look;
	if (bGameCheckLook || !ReadDonorCheckLook(this, Look))
	{
		return; // tried again from Refresh, in case the panel's checkbox wasn't set up yet when this bar was
	}
	bGameCheckLook = true;
	UncheckedBrush = Look.Unchecked;
	CheckedBrush = Look.Checked;
	CheckMark->SetBrush(Look.Mark);
	CheckMark->SetColorAndOpacity(Look.MarkColor);
	CheckBox->SetVisibility(ESlateVisibility::Collapsed);
	CheckBackground->SetVisibility(ESlateVisibility::HitTestInvisible);
	SetChecked(CheckBox->IsChecked());
}

void UEasyDDAutoUploadBar::SetChecked(const bool bChecked)
{
	CheckBox->SetIsChecked(bChecked);
	if (bGameCheckLook)
	{
		CheckBackground->SetBrush(bChecked ? CheckedBrush : UncheckedBrush);
		CheckMark->SetVisibility(bChecked ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	}
}

void UEasyDDAutoUploadBar::OnToggleClicked()
{
	Toggle();
}

void UEasyDDAutoUploadBar::OnEditClicked()
{
	const UWidgetTree* Tree = EasyDD::AutoUploadUI::Detail::PanelTree(this);
	if (UEasyDDAutoUploadPicker* Picker = Tree ? Cast<UEasyDDAutoUploadPicker>(Tree->FindWidget(EasyDD::AutoUploadUI::Detail::PickerName)) : nullptr)
	{
		Picker->Open();
	}
}

void UEasyDDAutoUploadBar::NativeOnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent)
{
	Super::NativeOnFocusChanging(PreviousFocusPath, NewWidgetPath, InFocusEvent);
	EasyDD::AutoUploadUI::Detail::UpdateFocusRings(this, FocusRings, NewWidgetPath);
	EasyDD::AutoUploadUI::Detail::TraceFocus(TEXT("bar"), NewWidgetPath);
}

void UEasyDDAutoUploadBar::FocusEdit()
{
	if (!EditButton || !EditButton->GetIsEnabled())
	{
		return;
	}
	APlayerController* Player = GetOwningPlayer();
	EasyDD::AutoUploadUI::Detail::GiveFocus(EditButton, Player);
	const bool bLanded = Player ? EditButton->HasUserFocus(Player) : EditButton->HasKeyboardFocus();
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE FOCUS f%llu FocusEdit first try: %s"), GFrameCounter, bLanded ? TEXT("landed") : TEXT("missed, retry next frame"));
#endif
	if (bLanded)
	{
		return;
	}
	// When the picker closes, this bar was Hidden until this frame, so Slate finds no path to it yet and the game's
	// own focus fallback takes over (pad_sp chain 03k: focus went to the depot list's Widget_FocusGrab). Try again
	// on the next frame, once the bar is laid out again.
	TWeakObjectPtr<UButton> WeakEdit(EditButton.Get());
	TWeakObjectPtr<APlayerController> WeakPlayer(Player);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakEdit, WeakPlayer](float)
	{
		if (WeakEdit.IsValid() && WeakEdit->GetIsEnabled())
		{
			EasyDD::AutoUploadUI::Detail::GiveFocus(WeakEdit.Get(), WeakPlayer.Get());
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
			const bool bRetryLanded = WeakPlayer.IsValid() ? WeakEdit->HasUserFocus(WeakPlayer.Get()) : WeakEdit->HasKeyboardFocus();
			UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE FOCUS f%llu FocusEdit retry: %s"), GFrameCounter, bRetryLanded ? TEXT("landed") : TEXT("missed"));
#endif
		}
		return false; // once
	}));
}

// --------------------------------------------------------------------------------------------------------------- tile

bool UEasyDDAutoUploadTile::Initialize()
{
	const bool bResult = Super::Initialize();
	if (!WidgetTree || WidgetTree->RootWidget)
	{
		return bResult;
	}
	Button = WidgetTree->ConstructWidget<UButton>();
	WidgetTree->RootWidget = Button;
	Frame = WidgetTree->ConstructWidget<UBorder>();
	Frame->SetPadding(FMargin(2.f));
	Frame->SetBrushColor(FLinearColor::Transparent);
	USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>();
	Size->SetWidthOverride(40.f);
	Size->SetHeightOverride(40.f);
	Icon = WidgetTree->ConstructWidget<UImage>();
	Size->AddChild(Icon);
	Frame->AddChild(Size);
	// The ring goes around the frame (the picked colour), not inside it, so it covers as little of the icon as it can.
	FocusRing = EasyDD::AutoUploadUI::Detail::MakeFocusRing(WidgetTree); // shown by the picker while this tile has focus
	UOverlay* Stack = WidgetTree->ConstructWidget<UOverlay>();
	for (UWidget* Part : {static_cast<UWidget*>(Frame.Get()), static_cast<UWidget*>(FocusRing.Get())})
	{
		UOverlaySlot* PartSlot = Stack->AddChildToOverlay(Part);
		PartSlot->SetHorizontalAlignment(HAlign_Fill);
		PartSlot->SetVerticalAlignment(VAlign_Fill);
	}
	Button->AddChild(Stack);
	Button->OnClicked.AddDynamic(this, &UEasyDDAutoUploadTile::OnClicked);
	Button->OnHovered.AddDynamic(this, &UEasyDDAutoUploadTile::OnHovered);
	Button->OnUnhovered.AddDynamic(this, &UEasyDDAutoUploadTile::OnUnhovered);
	return bResult;
}

void UEasyDDAutoUploadTile::Setup(UEasyDDAutoUploadPicker* InPicker, const TSubclassOf<UFGItemDescriptor> InItem, const FText& InName, const FButtonStyle* Style)
{
	Picker = InPicker;
	Item = InItem;
	ItemName = InName;
	SearchName = InName.ToString();
	if (Style)
	{
		// The panel's hover brush is orange, and the game shows it on gamepad focus too: a focused tile looked picked
		// (pad_sp chain 03k shots 3 and 5). Tiles get a faint grey instead, so orange only ever means picked.
		FButtonStyle TileStyle = *Style;
		FSlateBrush Hover;
		Hover.TintColor = FSlateColor(FLinearColor(0.13f, 0.13f, 0.14f, 1.f));
		FSlateBrush Press = Hover;
		Press.TintColor = FSlateColor(FLinearColor(0.2f, 0.2f, 0.21f, 1.f));
		TileStyle.SetHovered(Hover).SetPressed(Press);
		Button->SetStyle(TileStyle);
	}
	if (UTexture2D* Texture = UFGItemDescriptor::GetSmallIcon(InItem))
	{
		Icon->SetBrushFromTexture(Texture);
	}
	SetToolTipText(InName);
}

void UEasyDDAutoUploadTile::SetState(const bool bPicked, const bool bLocked)
{
	Frame->SetBrushColor(bPicked && !bLocked ? EasyDD::AutoUploadUI::Detail::Accent : FLinearColor::Transparent);
	Icon->SetOpacity(bLocked ? 0.25f : (bPicked ? 1.f : 0.55f));
	Button->SetIsEnabled(!bLocked);
	SetToolTipText(bLocked
		? FText::Format(LOCTEXT("TileLocked", "{0}\nEquipment always stays with you in this mode"), ItemName)
		: ItemName);
}

void UEasyDDAutoUploadTile::OnClicked()
{
	if (UEasyDDAutoUploadPicker* Owner = Picker.Get())
	{
		Owner->TogglePick(Item);
	}
}

void UEasyDDAutoUploadTile::OnHovered()
{
	if (UEasyDDAutoUploadPicker* Owner = Picker.Get())
	{
		Owner->SetHoveredTile(this, true);
	}
}

void UEasyDDAutoUploadTile::OnUnhovered()
{
	if (UEasyDDAutoUploadPicker* Owner = Picker.Get())
	{
		Owner->SetHoveredTile(this, false);
	}
}

// ------------------------------------------------------------------------------------------------------------- picker

/**
 * Esc and the gamepad's back button close only the picker. The game closes the whole panel on those keys from places a
 * child widget cannot get ahead of: Esc through its pause action (UFGGameUI::Native_HandlePauseGamePressed ->
 * UFGInteractWidget::OnEscapePressed), B most likely through the panel's keybindings (the hint bar's "B Close"; which
 * pass is unconfirmed), which may be evaluated in the tunnelling preview pass (EKeybindingEvaluationMethod::
 * UsePreviewEvent), where ancestors come first. An input preprocessor runs before all of that (pad_sp chain 02v: B with
 * the picker open closed the inventory).
 *
 * It is registered when the picker first opens, so it sits behind the game's own preprocessor (UFGPlayerInputPreProcessor,
 * registered when play starts) and sees keys after the game applies its select/cancel swap (FG.SelectCancelSwap), which
 * re-sends the swapped key. While the picker is closed it only swallows the release and repeats of a key it took, so the
 * panel never sees half a key press.
 */
class FEasyDDPickerBackKeys : public IInputProcessor
{
public:
	explicit FEasyDDPickerBackKeys(UEasyDDAutoUploadPicker* InPicker) : Picker(InPicker) {}

	virtual void Tick(const float, FSlateApplication&, TSharedRef<ICursor>) override {}

	virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& Event) override
	{
		const bool bTaken = TakeKeyDown(Event);
		EasyDD::AutoUploadUI::Detail::TraceKey(TEXT("back-preprocessor"), TEXT("down"), Event, Picker.Get(), bTaken ? TEXT("taken") : TEXT("passed"));
		return bTaken;
	}

	virtual bool HandleKeyUpEvent(FSlateApplication&, const FKeyEvent& Event) override
	{
		const bool bTaken = Taken.Remove(Event.GetKey()) > 0;
		EasyDD::AutoUploadUI::Detail::TraceKey(TEXT("back-preprocessor"), TEXT("up"), Event, Picker.Get(), bTaken ? TEXT("taken") : TEXT("passed"));
		return bTaken;
	}

	virtual const TCHAR* GetDebugName() const override { return TEXT("EasyDDAutoUploadPickerBackKeys"); }

private:
	bool TakeKeyDown(const FKeyEvent& Event)
	{
		const FKey Key = Event.GetKey();
		UEasyDDAutoUploadPicker* Owner = Picker.Get();
		if (Owner && Owner->IsOpen() && (Key.IsGamepadKey() || Key == EKeys::Escape) && !Owner->IsOnScreen())
		{
			// The depot panel was folded away with the picker open (a mouse click on the arrow in its title; the pad's key
			// for that stays here). The key is for what the player sees now, not for a hidden picker.
			Owner->Leave();
		}
		if (Owner && Owner->IsOpen() && IsOwnersUser(*Owner, Event))
		{
			EUINavigation Direction = EUINavigation::Invalid;
			if (DPadDirection(Key, Direction))
			{
				Taken.Add(Key);
				Owner->PadNavigate(Direction, static_cast<int32>(Event.GetUserIndex())); // repeats (held D-pad) move again
				return true;
			}
		}
		if (Taken.Contains(Key))
		{
			return true; // a repeat of a key already taken
		}
		if (!Owner || !Owner->IsOpen() || !IsOwnersUser(*Owner, Event))
		{
			return false;
		}
		if (IsBackKey(Event))
		{
			Taken.Add(Key);
			Owner->Back();
			return true;
		}
		if (IsKeptFromPanel(Event))
		{
			Taken.Add(Key);
			return true;
		}
		return false;
	}

	/**
	 * The depot panel binds D-pad and left stick Up/Down as preview keybindings (it scrolls its depot list; EasyDD.Dev.Keys
	 * in pad_sp chain 04f: Gamepad_DPad_Down -> "Handle Down Scrolling Start", eval UsePreviewEvent | AllowKeyRepeat, no
	 * focus widget). The preview pass reaches the panel before the picker inside it, so Down never became navigation
	 * (chains 03c, 03k, 04b), and the hidden list scrolled; when it showed again after the picker closed, it moved focus
	 * to its entry (04f: 7 frames after B). This preprocessor runs before Slate routes the key, so the open picker gets
	 * the D-pad first. The stick's key events only feed those panel bindings; its navigation comes from the analog axes
	 * (FNavigationConfig: Gamepad_LeftX/LeftY), which reach NativeOnNavigation.
	 */
	static bool DPadDirection(const FKey& Key, EUINavigation& Out)
	{
		if (Key == EKeys::Gamepad_DPad_Up) { Out = EUINavigation::Up; return true; }
		if (Key == EKeys::Gamepad_DPad_Down) { Out = EUINavigation::Down; return true; }
		if (Key == EKeys::Gamepad_DPad_Left) { Out = EUINavigation::Left; return true; }
		if (Key == EKeys::Gamepad_DPad_Right) { Out = EUINavigation::Right; return true; }
		return false;
	}

	/**
	 * The open picker is modal for the gamepad: every other pad key stays here, except A, which clicks the focused control.
	 * The panel around it binds nearly all of them (EasyDD.Dev.Keys, dev.24 run): right stick Left/Right switches to the
	 * player inventory and Up/Down walks the hidden depot list, LB/RB change the tab, View jumps to the hidden search box,
	 * Menu flips "Take from inventory", X pins. Each would act on something covered, or take focus out of an open picker.
	 * A repeat whose press came before the picker opened (Y still held) passes, so the panel sees that key's release too.
	 * The sticks' analog axes are separate events: left moves focus through Slate, right scrolls (NativeOnAnalogValueChanged).
	 */
	static bool IsKeptFromPanel(const FKeyEvent& Event)
	{
		const FKey Key = Event.GetKey();
		return Key.IsGamepadKey() && Key != EKeys::Gamepad_FaceButton_Bottom && !Event.IsRepeat();
	}

	/** Explicit keys only: a navigation-config lookup could also map keys that matter while typing in the search box. */
	static bool IsBackKey(const FKeyEvent& Event)
	{
		const FKey Key = Event.GetKey();
		return Key == EKeys::Escape || Key == EKeys::Gamepad_FaceButton_Right;
	}

	static bool IsOwnersUser(UEasyDDAutoUploadPicker& Owner, const FKeyEvent& Event)
	{
		ULocalPlayer* Local = Owner.GetOwningLocalPlayer();
		const TSharedPtr<FSlateUser> User = Local ? Local->GetSlateUser() : nullptr;
		// One local player in this game; checked anyway. (Slate user indices are int32, key events carry a uint32.)
		return !User.IsValid() || static_cast<uint32>(User->GetUserIndex()) == Event.GetUserIndex();
	}

	TWeakObjectPtr<UEasyDDAutoUploadPicker> Picker;
	TSet<FKey> Taken;
};

/**
 * dev.23 probe (spike builds only): logs pad keys and Esc in the Overlay bucket, ahead of every Game-bucket preprocessor
 * (the game's own and FEasyDDPickerBackKeys). Passes everything on. Compared with the back-preprocessor and picker
 * lines, it shows where D-pad Down and B's release go (pad_sp chain 04b: Down never moved; after B focus left Edit...).
 */
class FEasyDDKeyTrace : public IInputProcessor
{
public:
	explicit FEasyDDKeyTrace(UEasyDDAutoUploadPicker* InPicker) : Picker(InPicker) {}

	virtual void Tick(const float, FSlateApplication&, TSharedRef<ICursor>) override {}

	virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& Event) override
	{
		EasyDD::AutoUploadUI::Detail::TraceKey(TEXT("first-preprocessor"), TEXT("down"), Event, Picker.Get(), TEXT("passed"));
		return false;
	}

	virtual bool HandleKeyUpEvent(FSlateApplication&, const FKeyEvent& Event) override
	{
		EasyDD::AutoUploadUI::Detail::TraceKey(TEXT("first-preprocessor"), TEXT("up"), Event, Picker.Get(), TEXT("passed"));
		return false;
	}

	virtual const TCHAR* GetDebugName() const override { return TEXT("EasyDDKeyTrace"); }

private:
	TWeakObjectPtr<UEasyDDAutoUploadPicker> Picker;
};

bool UEasyDDAutoUploadPicker::Initialize()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	const bool bResult = Super::Initialize();
	if (!WidgetTree || WidgetTree->RootWidget)
	{
		return bResult;
	}
	UBorder* Background = WidgetTree->ConstructWidget<UBorder>();
	Background->SetBrushColor(FLinearColor(0.018f, 0.018f, 0.022f, 0.98f));
	Background->SetPadding(FMargin(10.f));
	WidgetTree->RootWidget = Background;
	UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>();
	Background->AddChild(Column);

	TitleText = WidgetTree->ConstructWidget<UTextBlock>();
	TitleText->SetText(LOCTEXT("PickerTitle", "Auto-upload: pick items"));
	Column->AddChildToVerticalBox(TitleText)->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));

	// One mode per row: side by side the longer label ran past the panel's edge (dev.11 screenshots).
	UVerticalBox* Modes = WidgetTree->ConstructWidget<UVerticalBox>();
	OnlyButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("OnlyButton"));
	OnlyText = WidgetTree->ConstructWidget<UTextBlock>();
	OnlyText->SetText(LOCTEXT("ModeOnly", "Only picked items"));
	OnlyText->SetJustification(ETextJustify::Center);
	FocusRings.Emplace(OnlyButton.Get(), SetButtonContent(WidgetTree, OnlyButton, OnlyText));
	ExceptButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("ExceptButton"));
	ExceptText = WidgetTree->ConstructWidget<UTextBlock>();
	ExceptText->SetText(LOCTEXT("ModeExcept", "Everything but picked items"));
	ExceptText->SetJustification(ETextJustify::Center);
	FocusRings.Emplace(ExceptButton.Get(), SetButtonContent(WidgetTree, ExceptButton, ExceptText));
	for (UButton* ModeButton : {OnlyButton.Get(), ExceptButton.Get()})
	{
		Modes->AddChildToVerticalBox(ModeButton)->SetPadding(FMargin(0.f, 0.f, 0.f, 2.f));
	}
	Column->AddChildToVerticalBox(Modes);

	ExplainText = WidgetTree->ConstructWidget<UTextBlock>();
	ExplainText->SetAutoWrapText(true);
	Column->AddChildToVerticalBox(ExplainText)->SetPadding(FMargin(0.f, 6.f, 0.f, 6.f));

	SearchBox = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(), TEXT("SearchBox"));
	SearchBox->SetHintText(LOCTEXT("Search", "Search items"));
	SearchBox->OnTextChanged.AddDynamic(this, &UEasyDDAutoUploadPicker::OnSearchChanged);
	Column->AddChildToVerticalBox(SearchBox)->SetPadding(FMargin(0.f, 0.f, 0.f, 6.f));

	GridScroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("GridScroll"));
	GridScroll->SetScrollWhenFocusChanges(EScrollWhenFocusChanges::AnimatedScroll); // the D-pad walks the grid and it follows
	Grid = WidgetTree->ConstructWidget<UWrapBox>();
	Grid->SetInnerSlotPadding(FVector2D(2.f, 2.f));
	GridScroll->AddChild(Grid);
	Column->AddChildToVerticalBox(GridScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));

	// The focused or hovered item's name: tooltips never show for gamepad focus, so without it a pad user picks by icon.
	NameText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("NameText"));
	NameText->SetText(FText::FromString(TEXT(" "))); // one line tall even when empty, so the list doesn't jump
	Column->AddChildToVerticalBox(NameText)->SetPadding(FMargin(0.f, 6.f, 0.f, 0.f));
	// The count gets its own line: next to three buttons it ran into "Reset to defaults" (dev.11 screenshots).
	CountText = WidgetTree->ConstructWidget<UTextBlock>();
	Column->AddChildToVerticalBox(CountText)->SetPadding(FMargin(0.f, 2.f, 0.f, 0.f));
	UHorizontalBox* Footer = WidgetTree->ConstructWidget<UHorizontalBox>();
	USpacer* FooterGap = WidgetTree->ConstructWidget<USpacer>();
	Footer->AddChildToHorizontalBox(FooterGap)->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); // buttons to the right
	ResetButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("ResetButton"));
	ClearButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("ClearButton"));
	DoneButton = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("DoneButton"));
	const TPair<UButton*, FText> FooterButtons[] = {
		{ResetButton.Get(), LOCTEXT("Reset", "Reset to defaults")},
		{ClearButton.Get(), LOCTEXT("Clear", "Clear all")},
		{DoneButton.Get(), LOCTEXT("Done", "Done")}};
	for (const TPair<UButton*, FText>& Entry : FooterButtons)
	{
		UTextBlock* Text = WidgetTree->ConstructWidget<UTextBlock>();
		Text->SetText(Entry.Value);
		FocusRings.Emplace(Entry.Key, SetButtonContent(WidgetTree, Entry.Key, Text));
		FooterTexts.Add(Text);
		Footer->AddChildToHorizontalBox(Entry.Key)->SetPadding(FMargin(4.f, 0.f, 0.f, 0.f));
	}
	ResetButton->SetToolTipText(LOCTEXT("ResetTip", "Back to the starting list: equipment, ammo and explosives, healing and food, and the fuel and filters equipment uses"));
	Column->AddChildToVerticalBox(Footer)->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));

	// The D-pad stays inside the picker: nothing outside it is part of picking (the player inventory is to the right).
	for (const EUINavigation Direction : {EUINavigation::Up, EUINavigation::Down, EUINavigation::Left, EUINavigation::Right})
	{
		SetNavigationRuleBase(Direction, EUINavigationRule::Stop);
	}

	OnlyButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadPicker::OnOnlyClicked);
	ExceptButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadPicker::OnExceptClicked);
	ResetButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadPicker::OnResetClicked);
	ClearButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadPicker::OnClearClicked);
	DoneButton->OnClicked.AddDynamic(this, &UEasyDDAutoUploadPicker::OnDoneClicked);
	return bResult;
}

void UEasyDDAutoUploadPicker::ApplyStyles()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	if (bStyled)
	{
		return;
	}
	bStyled = true;
	LogStylesOnce(this);
	const UButton* DonorB = DonorButton(this);
	if (DonorB)
	{
		for (UButton* Button : {OnlyButton.Get(), ExceptButton.Get(), ResetButton.Get(), ClearButton.Get(), DoneButton.Get()})
		{
			Button->SetStyle(DonorB->GetStyle());
		}
	}
	if (const UTextBlock* Donor = DonorText(this))
	{
		TArray<UTextBlock*> Texts = {OnlyText.Get(), ExceptText.Get(), ExplainText.Get(), NameText.Get(), CountText.Get()};
		for (UTextBlock* Text : FooterTexts)
		{
			Texts.Add(Text);
		}
		for (UTextBlock* Text : Texts)
		{
			Text->SetFont(Donor->GetFont());
			Text->SetColorAndOpacity(Donor->GetColorAndOpacity());
		}
		FSlateFontInfo TitleFont = Donor->GetFont();
		TitleFont.Size += 4;
		TitleText->SetFont(TitleFont);
		SearchBox->WidgetStyle.SetFont(Donor->GetFont());
	}
	SearchBox->WidgetStyle.SetForegroundColor(FSlateColor(FLinearColor::White));
	FSlateBrush Field;
	Field.TintColor = FSlateColor(FLinearColor(0.06f, 0.06f, 0.07f, 1.f));
	SearchBox->WidgetStyle.SetBackgroundImageNormal(Field).SetBackgroundImageHovered(Field).SetBackgroundImageFocused(Field);
	SearchBox->SynchronizeProperties();
}

bool UEasyDDAutoUploadPicker::IsOpen() const
{
	return bOpen;
}

UEasyDDConfigRCO* UEasyDDAutoUploadPicker::GetRco() const
{
	return EasyDD::AutoUploadUI::Detail::RcoFor(this);
}

EEasyDDAutoUploadList UEasyDDAutoUploadPicker::EditedList() const
{
	return Editing.Mode == EEasyDDAutoUploadMode::OnlyListed ? EEasyDDAutoUploadList::Auto : EEasyDDAutoUploadList::Never;
}

void UEasyDDAutoUploadPicker::Open()
{
	UEasyDDConfigRCO* Rco = GetRco();
	if (!Rco || !Rco->HasAutoUploadState())
	{
		return;
	}
	Initialize(); // normally done when the panel was built; a no-op then
	ApplyStyles();
	Editing = Rco->GetAutoUploadSettings();
	HoveredTile.Reset();
	FocusedTile.Reset();
	Filter.Reset();
	SearchBox->SetText(FText::GetEmpty());
	BuildTiles();
	UpdateView();
	bOpen = true;
	SetVisibility(ESlateVisibility::Visible);
	InstallPadHints();
	if (!BackKeys.IsValid() && FSlateApplication::IsInitialized())
	{
		BackKeys = MakeShared<FEasyDDPickerBackKeys>(this);
		FSlateApplication::Get().RegisterInputPreProcessor(BackKeys); // appended: behind the game's own (see the class)
	}
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	if (!KeyTrace.IsValid() && FSlateApplication::IsInitialized())
	{
		KeyTrace = MakeShared<FEasyDDKeyTrace>(this);
		FSlateApplication::Get().RegisterInputPreProcessor(KeyTrace, EInputPreProcessorType::Overlay);
	}
#endif
	SetCoveredHidden(true);
	FocusFirst();
}

/**
 * The game's hint bar while the picker is open: "A Select" and "B Done" instead of the panel's "Switch Area" and "Close".
 * bIsPopup is the game's own switch for that (1.2.5.1, read from the disassembly, 2026-12-26):
 * - UFGButtonHintSubsystem::UpdateKeyHintsFromFocusPath collects hints from the focused widget up and stops at a popup;
 * - NativeOnFocusChanging puts focus back when navigation (not SetUserFocus or a click) would leave a popup;
 * - NativeOnKeyDown/Up handle every key that is not a navigation key, so nothing behind a popup sees it.
 * The last one would also swallow keyboard keys such as the one that closes the inventory, so it is on in gamepad UI only.
 * Both bindings are hints without a callback, like the game's own "Upload": A clicks the focused control through Slate,
 * and FEasyDDPickerBackKeys takes B before it gets here.
 */
void UEasyDDAutoUploadPicker::InstallPadHints()
{
	const auto Hint = [](const FKey& Key, const FText& Text)
	{
		FFGKeybinding Binding;
		Binding.Key = Key;
		Binding.HintText = Text;
		return Binding;
	};
	OverwriteKeybindings({Hint(EKeys::Gamepad_FaceButton_Bottom, LOCTEXT("PadHintSelect", "Select")),
		Hint(EKeys::Gamepad_FaceButton_Right, LOCTEXT("Done", "Done"))});
	bIsPopup = UFGBlueprintFunctionLibrary::ShouldShowGamepadUI(this);
	UFGBlueprintFunctionLibrary::NotifyKeyHintsChanged(this);
}

void UEasyDDAutoUploadPicker::OnInputDeviceTypeChanged_Implementation(const EInputDeviceType DeviceType)
{
	Super::OnInputDeviceTypeChanged_Implementation(DeviceType);
	if (bOpen)
	{
		InstallPadHints();
	}
}

FReply UEasyDDAutoUploadPicker::NativeOnAnalogValueChanged(const FGeometry& InGeometry, const FAnalogInputEvent& InAnalogEvent)
{
	const FKey Key = InAnalogEvent.GetKey();
	if (!bOpen || (Key != EKeys::Gamepad_RightX && Key != EKeys::Gamepad_RightY))
	{
		return Super::NativeOnAnalogValueChanged(InGeometry, InAnalogEvent);
	}
	// The scroll box can do this itself (SetAnalogMouseWheelKey), but by a full wheel step per event, and a held stick sends
	// one event per frame: far too fast, and faster still at a higher frame rate. Focus stays; the next move scrolls to it.
	constexpr float DeadZone = 0.25f;
	constexpr float UnitsPerSecond = 600.f; // about 14 rows
	const float Value = InAnalogEvent.GetAnalogValue(); // +1 is up
	if (Key == EKeys::Gamepad_RightY && GridScroll && FMath::Abs(Value) > DeadZone)
	{
		const float Step = Value * UnitsPerSecond * static_cast<float>(FApp::GetDeltaTime());
		GridScroll->SetScrollOffset(FMath::Clamp(GridScroll->GetScrollOffset() - Step, 0.f, GridScroll->GetScrollOffsetOfEnd()));
	}
	return FReply::Handled();
}

void UEasyDDAutoUploadPicker::SetCoveredHidden(const bool bHidden)
{
	if (!bHidden)
	{
		for (const TPair<TWeakObjectPtr<UWidget>, ESlateVisibility>& Entry : Covered)
		{
			UWidget* Live = Entry.Key.Get();
			// Only what is still as this picker left it: if the game changed a widget meanwhile, its change stands.
			if (Live && Live->GetVisibility() == ESlateVisibility::Hidden)
			{
				Live->SetVisibility(Entry.Value);
			}
		}
		Covered.Reset();
		return;
	}
	const UPanelWidget* Parent = GetParent();
	if (!Parent || Covered.Num() > 0)
	{
		return;
	}
	// The picker covers the whole canvas it sits in (anchored to all four edges), so every sibling is under it. Hidden
	// (not disabled: dev.20 disabled them and the D-pad still went into the depot list below, pad_sp chain 03c) keeps
	// their layout but takes them out of hit-testing and focus navigation. Ones that cannot take focus are left alone.
	for (UWidget* Sibling : Parent->GetAllChildren())
	{
		if (!Sibling || Sibling == this)
		{
			continue;
		}
		const ESlateVisibility Was = Sibling->GetVisibility();
		if (Was == ESlateVisibility::Visible || Was == ESlateVisibility::SelfHitTestInvisible)
		{
			Sibling->SetVisibility(ESlateVisibility::Hidden);
			Covered.Emplace(Sibling, Was);
		}
	}
}

void UEasyDDAutoUploadPicker::FocusFirst()
{
	UWidget* Target = nullptr;
	if (UFGBlueprintFunctionLibrary::ShouldShowGamepadUI(this))
	{
		// Gamepad: the first item that can be picked.
		for (const UEasyDDAutoUploadTile* Tile : Tiles)
		{
			UButton* Button = Tile ? Tile->GetButton() : nullptr;
			if (Button && Tile->GetVisibility() == ESlateVisibility::Visible && Button->GetIsEnabled())
			{
				Target = Button;
				break;
			}
		}
	}
	else
	{
		// Mouse and keyboard: the search box, so typing filters at once (a focused tile looked picked, 03c screenshot 2).
		Target = SearchBox;
	}
	if (!Target)
	{
		Target = Editing.Mode == EEasyDDAutoUploadMode::OnlyListed ? OnlyButton.Get() : ExceptButton.Get();
	}
	APlayerController* Player = GetOwningPlayer();
	EasyDD::AutoUploadUI::Detail::GiveFocus(Target, Player);
	if (Player ? HasUserFocusedDescendants(Player) : HasFocusedDescendants())
	{
		return;
	}
	// The picker was collapsed until now; if Slate could not route to it yet, try once more on the next frame.
	TWeakObjectPtr<UWidget> WeakTarget(Target);
	TWeakObjectPtr<APlayerController> WeakPlayer(Player);
	TWeakObjectPtr<UEasyDDAutoUploadPicker> WeakThis(this);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, WeakTarget, WeakPlayer](float)
	{
		if (WeakThis.IsValid() && WeakThis->IsOpen() && WeakTarget.IsValid())
		{
			EasyDD::AutoUploadUI::Detail::GiveFocus(WeakTarget.Get(), WeakPlayer.Get());
		}
		return false; // once
	}));
}

void UEasyDDAutoUploadPicker::NativeOnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent)
{
	Super::NativeOnFocusChanging(PreviousFocusPath, NewWidgetPath, InFocusEvent);
	EasyDD::AutoUploadUI::Detail::UpdateFocusRings(this, FocusRings, NewWidgetPath);
	EasyDD::AutoUploadUI::Detail::TraceFocus(TEXT("picker"), NewWidgetPath);
	FocusedTile.Reset();
	for (UEasyDDAutoUploadTile* Tile : Tiles)
	{
		const UButton* Button = Tile ? Tile->GetButton() : nullptr;
		const TSharedPtr<SWidget> Slate = Button ? Button->GetCachedWidget() : nullptr;
		if (Slate.IsValid() && NewWidgetPath.ContainsWidget(Slate.Get()))
		{
			FocusedTile = Tile;
			break;
		}
	}
	UpdateNameLine();
}

void UEasyDDAutoUploadPicker::SetHoveredTile(UEasyDDAutoUploadTile* Tile, const bool bHovered)
{
	if (bHovered)
	{
		HoveredTile = Tile;
	}
	else if (HoveredTile.Get() == Tile)
	{
		HoveredTile.Reset();
	}
	UpdateNameLine();
}

FText UEasyDDAutoUploadPicker::GetNameLine() const
{
	return NameText ? NameText->GetText() : FText::GetEmpty();
}

void UEasyDDAutoUploadPicker::UpdateNameLine()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	if (!NameText)
	{
		return;
	}
	// The mouse wins (it is what the player is looking at); gamepad focus otherwise. A tile the search just hid may
	// never get its unhover event, so only a shown tile counts.
	const UEasyDDAutoUploadTile* Tile = HoveredTile.Get();
	if (!Tile || Tile->GetVisibility() != ESlateVisibility::Visible)
	{
		Tile = UFGBlueprintFunctionLibrary::ShouldShowGamepadUI(this) ? FocusedTile.Get() : nullptr;
	}
	if (!bOpen || !Tile || Tile->GetVisibility() != ESlateVisibility::Visible)
	{
		NameText->SetText(FText::FromString(TEXT(" ")));
		return;
	}
	const bool bOnly = Editing.Mode == EEasyDDAutoUploadMode::OnlyListed;
	if (!bOnly && IsLockedInExceptMode(Tile->Item.Get()))
	{
		NameText->SetText(FText::Format(LOCTEXT("NameLocked", "{0} - always stays"), Tile->GetItemName()));
	}
	else if (Editing.List(EditedList()).Contains(Tile->Item))
	{
		NameText->SetText(FText::Format(LOCTEXT("NamePicked", "{0} - picked"), Tile->GetItemName()));
	}
	else
	{
		NameText->SetText(Tile->GetItemName());
	}
}

TArray<const UEasyDDAutoUploadTile*> UEasyDDAutoUploadPicker::ShownTiles(int32& OutColumns) const
{
	TArray<const UEasyDDAutoUploadTile*> Shown;
	float FirstRowY = 0.f;
	OutColumns = 0;
	for (const UEasyDDAutoUploadTile* Tile : Tiles)
	{
		if (!Tile || !Tile->GetButton() || Tile->GetVisibility() != ESlateVisibility::Visible)
		{
			continue;
		}
		const float Y = Tile->GetCachedGeometry().GetAbsolutePosition().Y;
		if (Shown.Num() == 0)
		{
			FirstRowY = Y;
		}
		if (OutColumns == Shown.Num() && FMath::Abs(Y - FirstRowY) < 1.f)
		{
			++OutColumns;
		}
		Shown.Add(Tile);
	}
	OutColumns = FMath::Max(OutColumns, 1);
	return Shown;
}

UWidget* UEasyDDAutoUploadPicker::NavigationTarget(const EUINavigation Direction, const int32 UserIndex) const
{
	const auto HasFocus = [UserIndex](const UWidget* Widget)
	{
		const TSharedPtr<SWidget> Slate = Widget ? Widget->GetCachedWidget() : nullptr;
		return Slate.IsValid() && (Slate->HasUserFocus(UserIndex).IsSet() || Slate->HasUserFocusedDescendants(UserIndex));
	};
	const auto Shown = [](const UWidget* Widget) { return Widget && Widget->GetVisibility() == ESlateVisibility::Visible; };

	int32 Columns = 0;
	TArray<UButton*> Cells;
	for (const UEasyDDAutoUploadTile* Tile : ShownTiles(Columns))
	{
		Cells.Add(Tile->GetButton());
	}
	TArray<UButton*> Footer;
	for (UButton* Button : {ResetButton.Get(), ClearButton.Get(), DoneButton.Get()})
	{
		if (Shown(Button) && Button->GetIsEnabled())
		{
			Footer.Add(Button);
		}
	}
	// Steps from Index by Step until an enabled tile (locked equipment tiles are disabled); INDEX_NONE if it leaves the range.
	const auto Walk = [&Cells](int32 Index, const int32 Step, const int32 Min, const int32 Max)
	{
		for (Index += Step; Index >= Min && Index <= Max; Index += Step)
		{
			if (Cells[Index]->GetIsEnabled())
			{
				return Index;
			}
		}
		return static_cast<int32>(INDEX_NONE);
	};
	// Entering the list from above or below also skips locked tiles: the last item is often one (Zipline), and A does
	// nothing there.
	const int32 FirstCell = Walk(-1, 1, 0, Cells.Num() - 1);
	const int32 LastCell = Walk(Cells.Num(), -1, 0, Cells.Num() - 1);
	UWidget* BelowModes = FirstCell != INDEX_NONE ? static_cast<UWidget*>(Cells[FirstCell]) : (Footer.Num() > 0 ? Footer.Last() : nullptr);

	const int32 Focused = Cells.IndexOfByPredicate(HasFocus);
	if (Focused != INDEX_NONE)
	{
		const int32 RowStart = Focused - Focused % Columns;
		const int32 Last = Cells.Num() - 1;
		int32 Next = INDEX_NONE;
		switch (Direction)
		{
		case EUINavigation::Left:
			Next = Walk(Focused, -1, RowStart, Last);
			break;
		case EUINavigation::Right:
			Next = Walk(Focused, 1, RowStart, FMath::Min(RowStart + Columns - 1, Last));
			break;
		case EUINavigation::Up:
			Next = Walk(Focused, -Columns, 0, Last);
			if (Next == INDEX_NONE)
			{
				return ExceptButton; // the mode buttons sit above the list (the search box needs a keyboard)
			}
			break;
		case EUINavigation::Down:
			Next = Walk(Focused, Columns, 0, Last);
			if (Next == INDEX_NONE && RowStart + Columns <= Last)
			{
				Next = Walk(Last + 1, -1, RowStart + Columns, Last); // the short last row
			}
			if (Next == INDEX_NONE)
			{
				return Footer.Num() > 0 ? Footer.Last() : nullptr; // Done
			}
			break;
		default:
			break;
		}
		return Next != INDEX_NONE ? Cells[Next] : nullptr;
	}
	if (HasFocus(OnlyButton))
	{
		return Direction == EUINavigation::Down ? ExceptButton.Get() : nullptr;
	}
	if (HasFocus(ExceptButton))
	{
		return Direction == EUINavigation::Up ? OnlyButton.Get() : (Direction == EUINavigation::Down ? BelowModes : nullptr);
	}
	if (HasFocus(SearchBox))
	{
		return Direction == EUINavigation::Up ? ExceptButton.Get() : (Direction == EUINavigation::Down ? BelowModes : nullptr);
	}
	const int32 InFooter = Footer.IndexOfByPredicate(HasFocus);
	if (InFooter != INDEX_NONE)
	{
		switch (Direction)
		{
		case EUINavigation::Left:
			return InFooter > 0 ? Footer[InFooter - 1] : nullptr;
		case EUINavigation::Right:
			return InFooter + 1 < Footer.Num() ? Footer[InFooter + 1] : nullptr;
		case EUINavigation::Up:
			return LastCell != INDEX_NONE ? static_cast<UWidget*>(Cells[LastCell]) : ExceptButton.Get();
		default:
			return nullptr;
		}
	}
	return nullptr;
}

FNavigationReply UEasyDDAutoUploadPicker::NativeOnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent, const FNavigationReply& InDefaultReply)
{
	// Explicit moves: Slate's own search never found the tile rows below the focused one (chains 03c and 03k: every Down
	// stayed put, or left for the depot list). A grid is simple enough to walk by index; the list scrolls to follow focus.
	const UWidget* Target = bOpen ? NavigationTarget(InNavigationEvent.GetNavigationType(), static_cast<int32>(InNavigationEvent.GetUserIndex())) : nullptr;
	const TSharedPtr<SWidget> Slate = Target ? Target->GetCachedWidget() : nullptr;
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	const FString Direction = StaticEnum<EUINavigation>()->GetNameStringByValue(static_cast<int64>(InNavigationEvent.GetNavigationType()));
	const FString Outcome = Slate.IsValid() ? FString::Printf(TEXT("explicit to %s"), *Target->GetName()) : FString(TEXT("default"));
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE KEYS f%llu picker navigation %s (picker %s): %s"), GFrameCounter, *Direction,
		bOpen ? TEXT("open") : TEXT("closed"), *Outcome);
#endif
	if (Slate.IsValid())
	{
		return FNavigationReply::Explicit(Slate);
	}
	return Super::NativeOnNavigation(MyGeometry, InNavigationEvent, InDefaultReply);
}

void UEasyDDAutoUploadPicker::PadNavigate(const EUINavigation Direction, const int32 UserIndex)
{
	APlayerController* Player = GetOwningPlayer();
	const bool bHasFocus = Player ? HasUserFocusedDescendants(Player) : HasFocusedDescendants();
	UWidget* Target = bHasFocus ? NavigationTarget(Direction, UserIndex) : nullptr;
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	const FString Name = StaticEnum<EUINavigation>()->GetNameStringByValue(static_cast<int64>(Direction));
	const FString Outcome = !bHasFocus ? FString(TEXT("nothing focused here: focus first")) : (Target ? Target->GetName() : FString(TEXT("stay")));
	UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE KEYS f%llu picker pad navigation %s: %s"), GFrameCounter, *Name, *Outcome);
#endif
	if (!bHasFocus)
	{
		FocusFirst(); // focus got lost: start over rather than leave the D-pad dead
	}
	else if (Target)
	{
		EasyDD::AutoUploadUI::Detail::GiveFocus(Target, Player); // the list scrolls to follow (SetScrollWhenFocusChanges)
	}
}

FReply UEasyDDAutoUploadPicker::NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	const FReply Reply = Super::NativeOnPreviewKeyDown(InGeometry, InKeyEvent);
	EasyDD::AutoUploadUI::Detail::TraceKey(TEXT("picker preview"), TEXT("down"), InKeyEvent, this, Reply.IsEventHandled() ? TEXT("handled") : TEXT("passed"));
	return Reply;
}

FReply UEasyDDAutoUploadPicker::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	const FReply Reply = Super::NativeOnKeyDown(InGeometry, InKeyEvent);
	EasyDD::AutoUploadUI::Detail::TraceKey(TEXT("picker bubble"), TEXT("down"), InKeyEvent, this, Reply.IsEventHandled() ? TEXT("handled") : TEXT("passed"));
	return Reply;
}

void UEasyDDAutoUploadPicker::Back()
{
	if (bOpen)
	{
		Close(true, true);
	}
}

void UEasyDDAutoUploadPicker::Leave()
{
	Close(true, false);
}

bool UEasyDDAutoUploadPicker::IsOnScreen() const
{
	const TSharedPtr<SWidget> Slate = GetCachedWidget();
	FWidgetPath Path;
	return Slate.IsValid() && FSlateApplication::IsInitialized() && FSlateApplication::Get().FindPathToWidget(Slate.ToSharedRef(), Path);
}

void UEasyDDAutoUploadPicker::StopBackKeys()
{
	if (FSlateApplication::IsInitialized())
	{
		const TSharedPtr<IInputProcessor> Processors[] = {BackKeys, KeyTrace};
		for (const TSharedPtr<IInputProcessor>& Processor : Processors)
		{
			if (Processor.IsValid())
			{
				FSlateApplication::Get().UnregisterInputPreProcessor(Processor);
			}
		}
	}
	BackKeys.Reset();
	KeyTrace.Reset();
}

void UEasyDDAutoUploadPicker::BuildTiles()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	if (Tiles.Num() > 0)
	{
		return; // once per panel; the item set does not change while it is open
	}
	// Items the player can have: ingredients and products of every recipe they have unlocked (what the game itself shows,
	// so nothing locked is spoiled), plus what they carry and what is in the depot. Then only real inventory items the
	// depot accepts. (dev.11 without this: 1001 entries, buildings, vehicles, paint swatches and splitter rules included.)
	// Unlocked recipes come from two places: the recipe manager's list is saved but not replicated, so on a multiplayer
	// client it may be empty; the purchased schematics are replicated, and their recipe unlocks give the same set.
	// Items on the auto-upload list always show, so they can be removed. Items on the never list show only when relevant:
	// its defaults cover every piece of equipment in the game, most of which the player doesn't have yet (the count line
	// says how many are hidden).
	UWorld* World = GetWorld();
	const AFGCentralStorageSubsystem* Depot = AFGCentralStorageSubsystem::Get(World);
	enum ESource : uint8 { FromRecipes = 1, FromSchematics = 2, Carried = 4, InDepot = 8, OnAutoList = 16 };
	TMap<UClass*, uint8> Sources;
	for (const TSubclassOf<UFGItemDescriptor>& Item : Editing.List(EEasyDDAutoUploadList::Auto))
	{
		Sources.FindOrAdd(Item.Get()) |= OnAutoList;
	}
	auto AddRecipe = [this, &Sources](const TSubclassOf<UFGRecipe>& Recipe, const uint8 Source)
	{
		if (!Recipe)
		{
			return;
		}
		for (const FItemAmount& Amount : UFGRecipe::GetProducts(Recipe))
		{
			Sources.FindOrAdd(Amount.ItemClass.Get()) |= Source;
		}
		for (const FItemAmount& Amount : UFGRecipe::GetIngredients(this, Recipe))
		{
			Sources.FindOrAdd(Amount.ItemClass.Get()) |= Source;
		}
	};
	int32 RecipeCount = 0, SchematicCount = 0, SchematicRecipeCount = 0;
	if (const AFGRecipeManager* Recipes = AFGRecipeManager::Get(World))
	{
		TArray<TSubclassOf<UFGRecipe>> Available;
		Recipes->GetAllAvailableRecipes(Available);
		RecipeCount = Available.Num();
		for (const TSubclassOf<UFGRecipe>& Recipe : Available)
		{
			AddRecipe(Recipe, FromRecipes);
		}
	}
	if (AFGSchematicManager* Schematics = AFGSchematicManager::Get(World))
	{
		TArray<TSubclassOf<UFGSchematic>> Purchased;
		Schematics->GetAllPurchasedSchematics(Purchased);
		SchematicCount = Purchased.Num();
		TArray<TSubclassOf<UFGRecipe>> Unlocked;
		for (const TSubclassOf<UFGSchematic>& Schematic : Purchased)
		{
			EasyDD::Items::AppendSchematicRecipes(Schematic, Unlocked); // warns once if the game's unlock type changed
		}
		SchematicRecipeCount = Unlocked.Num();
		for (const TSubclassOf<UFGRecipe>& Recipe : Unlocked)
		{
			AddRecipe(Recipe, FromSchematics);
		}
	}
	if (const AFGCharacterPlayer* Player = Cast<AFGCharacterPlayer>(GetOwningPlayerPawn()); Player && EasyDD::Inventory::TypesMatch())
	{
		for (const UFGInventoryComponent* Inventory : {EasyDD::Inventory::PlayerMain(Player), EasyDD::Inventory::PlayerUpload(Player)})
		{
			const int32 Slots = Inventory ? EasyDD::Inventory::NumSlots(Inventory) : 0;
			for (int32 Index = 0; Index < Slots; ++Index)
			{
				FInventoryStack Stack;
				if (EasyDD::Inventory::GetStack(Inventory, Index, Stack) && Stack.HasItems())
				{
					Sources.FindOrAdd(Stack.Item.GetItemClass().Get()) |= Carried;
				}
			}
		}
	}
	TArray<TPair<FText, TSubclassOf<UFGItemDescriptor>>> Items;
	for (TObjectIterator<UClass> It; It; ++It)
	{
		UClass* Class = *It;
		if (!Class->IsChildOf(UFGItemDescriptor::StaticClass()) || !EasyDD::Items::IsListableItem(Class))
		{
			continue;
		}
		uint8& Source = Sources.FindOrAdd(Class);
		if (Depot && Depot->GetNumItemsFromCentralStorage(Class) > 0)
		{
			Source |= InDepot;
		}
		if (!(Source & OnAutoList) && (Source == 0 || !IsInventoryItemClass(Class)
			|| (Depot && !Depot->CanUploadInventoryItemToCentralStorage(FInventoryItem(Class)))))
		{
			continue;
		}
		Items.Emplace(UFGItemDescriptor::GetItemName(Class), Class);
		TileItems.Add(Class);
	}
	UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload UI: item sources: %d available recipes, %d purchased schematics (%d recipe unlocks)"),
		RecipeCount, SchematicCount, SchematicRecipeCount);
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
	for (const TPair<FText, TSubclassOf<UFGItemDescriptor>>& Entry : Items)
	{
		const uint8 Source = Sources.FindRef(Entry.Value.Get());
		UE_LOG(LogEasyDDConfig, Log, TEXT("SPIKE PICKER %s '%s' sources=%s%s%s%s%s%s%s"), *Entry.Value->GetName(), *Entry.Key.ToString(),
			(Source & FromRecipes) ? TEXT("R") : TEXT("-"), (Source & FromSchematics) ? TEXT("S") : TEXT("-"),
			(Source & Carried) ? TEXT("C") : TEXT("-"), (Source & InDepot) ? TEXT("D") : TEXT("-"), (Source & OnAutoList) ? TEXT("A") : TEXT("-"),
			IsLockedInExceptMode(Entry.Value.Get()) ? TEXT(" equipment") : TEXT(""),
			UFGItemDescriptor::GetSmallIcon(Entry.Value) ? TEXT("") : TEXT(" NO-ICON"));
	}
#endif
	Items.Sort([](const TPair<FText, TSubclassOf<UFGItemDescriptor>>& A, const TPair<FText, TSubclassOf<UFGItemDescriptor>>& B)
	{
		return A.Key.CompareToCaseIgnored(B.Key) < 0;
	});
	const UButton* Donor = DonorButton(this);
	for (const TPair<FText, TSubclassOf<UFGItemDescriptor>>& Entry : Items)
	{
		UEasyDDAutoUploadTile* Tile = CreateWidget<UEasyDDAutoUploadTile>(GetOwningPlayer(), UEasyDDAutoUploadTile::StaticClass());
		if (!Tile)
		{
			continue;
		}
		Tile->Setup(this, Entry.Value, Entry.Key, Donor ? &Donor->GetStyle() : nullptr);
		Grid->AddChildToWrapBox(Tile);
		Tiles.Add(Tile);
		FocusRings.Emplace(Tile->GetButton(), Tile->GetFocusRing());
	}
	UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload UI: picker lists %d items"), Tiles.Num());
}

void UEasyDDAutoUploadPicker::UpdateView()
{
	using namespace EasyDD::AutoUploadUI::Detail;
	const bool bOnly = Editing.Mode == EEasyDDAutoUploadMode::OnlyListed;
	OnlyText->SetColorAndOpacity(FSlateColor(bOnly ? Accent : Dim));
	ExceptText->SetColorAndOpacity(FSlateColor(bOnly ? Dim : Accent));
	ExplainText->SetText(bOnly
		? LOCTEXT("ExplainOnly", "The items you pick go to your upload slots by themselves. Nothing else does.")
		: LOCTEXT("ExplainExcept", "Everything goes to your upload slots by itself, except the items you pick. Equipment you carry always stays."));
	ResetButton->SetVisibility(bOnly ? ESlateVisibility::Collapsed : ESlateVisibility::Visible);

	const TArray<TSubclassOf<UFGItemDescriptor>>& Picked = Editing.List(EditedList());
	const TSet<TSubclassOf<UFGItemDescriptor>> PickedSet(Picked);
	for (UEasyDDAutoUploadTile* Tile : Tiles)
	{
		const bool bShow = Filter.IsEmpty() || Tile->SearchName.Contains(Filter, ESearchCase::IgnoreCase);
		Tile->SetVisibility(bShow ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		Tile->SetState(PickedSet.Contains(Tile->Item), !bOnly && IsLockedInExceptMode(Tile->Item.Get()));
	}
	int32 Shown = 0;
	for (const TSubclassOf<UFGItemDescriptor>& Item : Picked)
	{
		Shown += TileItems.Contains(Item.Get()) ? 1 : 0;
	}
	CountText->SetText(PickedCount(Picked.Num(), Shown));
	UpdateNameLine(); // A on the focused tile changes its "picked"
}

void UEasyDDAutoUploadPicker::SetMode(const EEasyDDAutoUploadMode Mode)
{
	Editing.Mode = Mode;
	UpdateView();
}

void UEasyDDAutoUploadPicker::TogglePick(const TSubclassOf<UFGItemDescriptor> Item)
{
	TArray<TSubclassOf<UFGItemDescriptor>>& List = Editing.List(EditedList());
	if (List.Remove(Item) == 0 && List.Num() < FEasyDDAutoUploadSettings::MaxListEntries)
	{
		List.Add(Item);
	}
	UpdateView();
}

void UEasyDDAutoUploadPicker::SetFilter(const FString& Text)
{
	Filter = Text.TrimStartAndEnd();
	UpdateView();
}

void UEasyDDAutoUploadPicker::Done()
{
	Close(true, true);
}

void UEasyDDAutoUploadPicker::OnOnlyClicked()
{
	SetMode(EEasyDDAutoUploadMode::OnlyListed);
}

void UEasyDDAutoUploadPicker::OnExceptClicked()
{
	SetMode(EEasyDDAutoUploadMode::AllExceptProtected);
}

void UEasyDDAutoUploadPicker::OnResetClicked()
{
	Editing.NeverUpload = Editing.NeverDefaults; // the server's defaults, sent with the state
	UpdateView();
}

void UEasyDDAutoUploadPicker::OnClearClicked()
{
	Editing.List(EditedList()).Reset();
	UpdateView();
}

void UEasyDDAutoUploadPicker::OnDoneClicked()
{
	Done();
}

void UEasyDDAutoUploadPicker::OnSearchChanged(const FText& Text)
{
	SetFilter(Text.ToString());
}

void UEasyDDAutoUploadPicker::Close(const bool bSend, const bool bFocusEdit)
{
	if (!bOpen)
	{
		return;
	}
	bOpen = false;
	UEasyDDConfigRCO* Rco = bSend ? GetRco() : nullptr;
	if (Rco && Rco->HasAutoUploadState())
	{
		Editing.bEnabled = Rco->GetAutoUploadSettings().bEnabled; // on/off belongs to the bar; never send a stale copy of it
	}
	if (Rco && Rco->HasAutoUploadState() && EasyDD::AutoUploadUI::Detail::Differs(Editing, Rco->GetAutoUploadSettings()))
	{
		// Only when something changed: the server applies any commit as an edit (record, log line, a pass, state back).
		Rco->SendAutoUploadSettings(Editing); // only the differences travel; the server answers with the new state
	}
	SetCoveredHidden(false);
	SetVisibility(ESlateVisibility::Collapsed);
	HoveredTile.Reset();
	FocusedTile.Reset();
	UpdateNameLine();
	const UWidgetTree* Tree = EasyDD::AutoUploadUI::Detail::PanelTree(this);
	if (UEasyDDAutoUploadBar* Bar = Tree ? Cast<UEasyDDAutoUploadBar>(Tree->FindWidget(EasyDD::AutoUploadUI::Detail::BarName)) : nullptr)
	{
		Bar->Refresh();
		if (bFocusEdit)
		{
			Bar->FocusEdit(); // a gamepad user lands back where they opened it, not on nothing
		}
	}
}

void UEasyDDAutoUploadPicker::NativeDestruct()
{
	Close(true, false); // the panel closing (Tab, or Esc / B after the picker) keeps what was picked
	StopBackKeys();
	Super::NativeDestruct();
}

void UEasyDDAutoUploadPicker::BeginDestroy()
{
	StopBackKeys(); // normally done in NativeDestruct; a widget can be collected without it
	Super::BeginDestroy();
}

#undef LOCTEXT_NAMESPACE
