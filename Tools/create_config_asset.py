"""Creates or updates /EasyDDConfig/EasyDDConfiguration, the mod's SML Mod Configuration asset.

Run headless from the project root (the editor must not be open):
  UnrealEditor-Cmd.exe FactoryGame.uproject -run=pythonscript -script="<this file>" -unattended -nullrhi -nosplash

The asset is a Blueprint because SML's Mod Options widgets come from its Blueprint property classes
(the native UConfigProperty::CreateEditorWidget returns null). Keys must match EasyDDConfigConstants.h.
"""
import unreal

ASSET_DIR = "/EasyDDConfig"
ASSET_NAME = "EasyDDConfiguration"
ASSET_PATH = f"{ASSET_DIR}/{ASSET_NAME}"
SML_PROPS = "/SML/Interface/UI/Menu/Mods/ConfigProperties"

HOST_NOTE = (
    "In multiplayer the host's or server's value is used. On a dedicated server, server admins see and change\n"
    "the server's values here while connected."
)

# The spinboxes allow the extreme maximums; the mod itself clamps to the normal maximums (20 and 100) unless
# "Allow extreme multipliers" is on. Keep these in sync with EasyDDConfigMath.h.
PROPERTIES = [
    {
        "key": "UploadSpeedMultiplier",
        "display_name": "Upload speed multiplier",
        "tooltip": (
            "Multiplies how fast Dimensional Depot Uploaders, and your own upload slots, send items, at every research level.\n"
            "1.0 = vanilla (15 items/min at base, 240 with all research). 2.0 doubles it.\n"
            "Up to 20. Higher values are used only with \"Allow extreme multipliers\" on (up to 10,000).\n" + HOST_NOTE
        ),
        "default": 1.0,
        "min": 0.1,
        "max": 10000.0,
    },
    {
        "key": "StackLimitMultiplier",
        "display_name": "Stack limit multiplier",
        "tooltip": (
            "Multiplies how many stacks of each item the Dimensional Depot can hold, including research upgrades.\n"
            "1.0 = vanilla (1 stack at base, 5 with all research). 3.0 triples it. It can't go below vanilla.\n"
            "Up to 100 (500 stacks per item). Higher values are used only with \"Allow extreme multipliers\" on.\n" + HOST_NOTE
        ),
        "default": 1.0,
        "min": 1.0,
        "max": 100000.0,
    },
    {
        # The spinbox allows the extreme maximum; the mod clamps to 20 unless "Allow extreme multipliers" is on
        # (EasyDDConfigMath.h: MaxExtraUploadSlots / MaxExtraUploadSlotsExtreme).
        "key": "ExtraUploadSlots",
        "type": "int",
        "display_name": "Extra upload slots",
        "tooltip": (
            "Adds upload-to-depot slots to every player's inventory, on top of the ones research gives (5 with all research).\n"
            "More slots make a longer queue, not faster uploads; for speed, use the upload speed multiplier.\n"
            "0 = vanilla. Up to 20, or up to 250 with \"Allow extreme multipliers\" on. They appear once research gave you upload slots.\n"
            "Lowering it never deletes items: items in the removed slots move to your other upload slots or your inventory,\n"
            "and a slot that still holds items stays until it is empty.\n"
            "The slots are saved with each character and stay if you remove the mod. To remove them first, set this to 0, load\n"
            "the save, then save it again before uninstalling.\n" + HOST_NOTE
        ),
        "default": 0,
        "min": 0,
        "max": 250,
    },
    {
        "key": "AutoUploadExistingItems",
        "type": "bool",
        "display_name": "Auto-upload items you already carry",
        "tooltip": (
            "On: listed items in your inventory move to the upload slots whenever one is free.\n"
            "Off: only items you pick up are moved, and only if a slot is free at that moment.\n"
            "This one is your own setting, even in multiplayer."
        ),
        "default": True,
    },
    {
        "key": "AllowAutoUpload",
        "type": "bool",
        "display_name": "Allow auto-upload",
        "tooltip": (
            "Lets players have chosen items moved to their upload slots automatically. Every player sets their own list, and it\n"
            "does nothing until they turn it on. Turn this off to stop auto-upload for everyone in this game; lists are kept.\n" + HOST_NOTE
        ),
        "default": True,
    },
    {
        "key": "AllowExtremeMultipliers",
        "type": "bool",
        "display_name": "Allow extreme multipliers (RISKY)",
        "tooltip": (
            "Raises the limits of the two multipliers above from x20 (upload speed) and x100 (stacks) to x10,000 and x100,000,\n"
            "and the extra upload slots from 20 to 250.\n"
            "The game's technical limits still apply on top: the depot can't hold more of one item than the game can count\n"
            "(the stack multiplier's tooltip shows that limit while this is on). Uploads are limited only by what is in each\n"
            "uploader and the room left in the depot, and by how much your PC or server can process: if the game can't keep\n"
            "up, it slows down or stutters, and real upload rates can end up below the configured ones.\n"
            "RISKS: very high values are untested territory. Huge upload rates cost CPU (and network traffic in multiplayer)\n"
            "and can cause lag, and huge depot amounts may confuse other mods. BACK UP YOUR SAVES before using it.\n"
            "Turning it off again clamps the multipliers back to the normal limits; nothing in the depot is deleted.\n"
            "Close and reopen the Mods menu after changing this, so the tooltips and limits shown are up to date.\n" + HOST_NOTE
        ),
        "default": False,
    },
    {
        "key": "BatchDepotNetworkUpdates",
        "type": "bool",
        "display_name": "Batch depot network updates (multiplayer)",
        "tooltip": (
            "Only matters when you host or run a dedicated server. Merges the Dimensional Depot's item-count messages and sends\n"
            "them about once a second, so busy depots don't disconnect players with \"Outgoing reliable buffer overflow\".\n"
            "Depot counts on screen then update about once a second instead of instantly. Leave it on unless you see a problem.\n"
            + HOST_NOTE
        ),
        "default": True,
    },
    {
        # Hidden in the Mods menu: only a dedicated server's own value matters, set in its cfg or with EasyDD.Set.
        "key": "AllowAdminMenuChanges",
        "type": "bool",
        "hidden": True,
        "display_name": "Allow admin menu changes (dedicated servers)",
        "tooltip": (
            "Dedicated servers only. Lets server admins change the server's Easy DD Config settings from their own Mods menu\n"
            "while connected. Set it to false in the server's EasyDDConfig.cfg to allow changes only through the cfg and console."
        ),
        "default": True,
    },
]


def fail(message):
    unreal.log_error(f"[EasyDDConfig] {message}")
    raise RuntimeError(message)


def load_sml_class(name):
    cls = unreal.load_class(None, f"{SML_PROPS}/{name}.{name}_C")
    if cls is None:
        fail(f"Could not load SML class {name}")
    return cls


def generated_class_of(blueprint):
    try:
        cls = unreal.BlueprintEditorLibrary.generated_class(blueprint)
        if cls is not None:
            return cls
    except Exception as error:  # library may be unavailable; fall back to loading by path
        unreal.log_warning(f"[EasyDDConfig] BlueprintEditorLibrary.generated_class failed: {error}")
    return unreal.load_class(None, f"{ASSET_PATH}.{ASSET_NAME}_C")


def get_or_create_blueprint():
    """Updates the existing asset in place, so the asset never has to be deleted.

    Tries loading first: in the headless commandlet the asset registry has not scanned the plugin, so
    does_asset_exist() says False for an asset that exists, and create_asset() then collides with it.
    """
    blueprint = unreal.load_asset(ASSET_PATH)
    if blueprint is not None:
        return blueprint
    factory = unreal.BlueprintFactory()
    factory.set_editor_property("parent_class", unreal.ModConfiguration)
    blueprint = unreal.AssetToolsHelpers.get_asset_tools().create_asset(ASSET_NAME, ASSET_DIR, unreal.Blueprint, factory)
    if blueprint is None:
        fail("create_asset returned None")
    return blueprint


def get_or_create_subobject(existing, cls, outer, name):
    """Reuses an existing instanced subobject of the right class, so re-running never clashes on the object name."""
    if existing is not None and existing.get_class() == cls:
        return existing
    return unreal.new_object(cls, outer=outer, name=name)


def main():
    blueprint = get_or_create_blueprint()
    cls = generated_class_of(blueprint)
    if cls is None:
        fail("No generated class for the Blueprint")
    cdo = unreal.get_default_object(cls)

    section_cls = load_sml_class("BP_ConfigPropertySection")
    property_classes = {
        "float": load_sml_class("BP_ConfigPropertyFloat"),
        "int": load_sml_class("BP_ConfigPropertyInteger"),
        "bool": load_sml_class("BP_ConfigPropertyBool"),
    }

    cdo.modify()
    root = get_or_create_subobject(cdo.get_editor_property("root_section"), section_cls, cdo, "RootSection")
    root.modify()
    existing_properties = root.get_editor_property("section_properties") or {}

    section_properties = {}
    for spec in PROPERTIES:
        kind = spec.get("type", "float")
        prop = get_or_create_subobject(existing_properties.get(spec["key"]), property_classes[kind], root, spec["key"])
        prop.modify()
        prop.set_editor_property("display_name", spec["display_name"])
        prop.set_editor_property("tooltip", spec["tooltip"])
        prop.set_editor_property("default_value", spec["default"])
        prop.set_editor_property("value", spec["default"])
        if kind == "float":
            prop.set_editor_property("widget_type", unreal.CP_FloatWidgetType.CPF_SPINBOX)
            prop.set_editor_property("min_value", spec["min"])
            prop.set_editor_property("max_value", spec["max"])
        elif kind == "int":
            prop.set_editor_property("widget_type", unreal.CP_IntegerWidgetType.CPI_SPINBOX)
            prop.set_editor_property("min_value", spec["min"])
            prop.set_editor_property("max_value", spec["max"])
        prop.set_editor_property("requires_world_reload", False)
        prop.set_editor_property("hidden", spec.get("hidden", False))
        section_properties[spec["key"]] = prop
    root.set_editor_property("section_properties", section_properties)
    # SML defaults sections to a horizontal list (with a scroll bar); the Mods menu reads top to bottom, so stack them.
    root.set_editor_property("widget_type", unreal.CP_SectionWidgetType.CPS_VERTICAL)

    config_id = unreal.ConfigId()
    config_id.set_editor_property("mod_reference", "EasyDDConfig")
    config_id.set_editor_property("config_category", "")
    cdo.set_editor_property("config_id", config_id)
    cdo.set_editor_property("display_name", "Easy DD Config")
    cdo.set_editor_property("description", "Dimensional Depot upload speed and stack limit (1.0 = vanilla), extra upload slots, auto-upload, and network batching for multiplayer.")
    cdo.set_editor_property("root_section", root)

    if not unreal.EditorAssetLibrary.save_loaded_asset(blueprint, False):
        fail("Saving the asset failed")
    unreal.log(f"[EasyDDConfig] Saved {ASSET_PATH}")

main()
