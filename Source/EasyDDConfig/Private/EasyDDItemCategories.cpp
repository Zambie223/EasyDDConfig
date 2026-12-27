#include "EasyDDItemCategories.h"

#include "EasyDDConfigLog.h"
#include "Equipment/FGAmmoType.h"
#include "Equipment/FGEquipment.h"
#include "Engine/World.h"
#include "FGInventoryComponent.h"
#include "FGRecipe.h"
#include "FGRecipeManager.h"
#include "FGSchematic.h"
#include "FGSchematicManager.h"
#include "ItemAmount.h"
#include "Unlocks/FGUnlockRecipe.h"
#include "Resources/FGConsumableDescriptor.h"
#include "Resources/FGEquipmentDescriptor.h"
#include "Resources/FGItemDescriptor.h"
#include "UObject/UnrealType.h"

namespace EasyDD::Items::Detail // named, not anonymous: unity builds merge files
{
	bool IsRealClass(const UClass* Class)
	{
		return Class && !Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
			&& !Class->GetName().StartsWith(TEXT("SKEL_")) && !Class->GetName().StartsWith(TEXT("REINST_"));
	}

	/** Adds every class referenced by the named property of Object: a class, an array of classes, or (with SubName) objects or structs holding one. */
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
}

namespace EasyDD::Items
{
	bool IsListableItem(const UClass* Class)
	{
		if (!Detail::IsRealClass(Class) || !Class->IsChildOf(UFGItemDescriptor::StaticClass()))
		{
			return false;
		}
		return !UFGItemDescriptor::GetItemName(const_cast<UClass*>(Class)).IsEmpty();
	}

	bool IsProtectedKind(const UClass* Class)
	{
		// Consumables are a kind of equipment descriptor; both count.
		return Class && (Class->IsChildOf(UFGEquipmentDescriptor::StaticClass()) || Class->IsChildOf(UFGAmmoType::StaticClass()));
	}

	bool AppendSchematicRecipes(const TSubclassOf<UFGSchematic> Schematic, TArray<TSubclassOf<UFGRecipe>>& Out)
	{
		// UFGUnlockRecipe::GetRecipesToUnlock is an inline field read; reflection keeps working if the field moves.
		static const FArrayProperty* RecipesProperty = FindFProperty<FArrayProperty>(UFGUnlockRecipe::StaticClass(), TEXT("mRecipes"));
		static const FClassProperty* RecipeClassProperty = RecipesProperty ? CastField<FClassProperty>(RecipesProperty->Inner) : nullptr;
		static bool bWarned = false;
		if (!RecipeClassProperty)
		{
			if (!bWarned)
			{
				bWarned = true;
				UE_LOG(LogEasyDDConfig, Warning, TEXT("Auto-upload: UFGUnlockRecipe::mRecipes not found; schematic recipe unlocks are skipped"));
			}
			return false;
		}
		if (!Schematic)
		{
			return true;
		}
		for (UFGUnlock* Unlock : UFGSchematic::GetUnlocks(Schematic))
		{
			if (!Unlock || !Unlock->IsA<UFGUnlockRecipe>())
			{
				continue;
			}
			FScriptArrayHelper Helper(RecipesProperty, RecipesProperty->ContainerPtrToValuePtr<void>(Unlock));
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				if (UClass* Recipe = Cast<UClass>(RecipeClassProperty->GetObjectPropertyValue(Helper.GetRawPtr(Index))))
				{
					Out.Add(Recipe);
				}
			}
		}
		return true;
	}

	FProtectedDefaults BuildProtectedDefaults(UWorld* World)
	{
		FProtectedDefaults Result;
		// Every recipe in the game: the recipe manager's full list, and every schematic's recipe unlocks (either may be
		// incomplete on some machine or at some moment; the union is what counts).
		TSet<TSubclassOf<UFGRecipe>> Recipes;
		int32 FromManager = 0, FromSchematics = 0;
		bool bHaveManagerList = false, bHaveSchematics = false;
		if (const AFGRecipeManager* RecipeManager = World ? AFGRecipeManager::Get(World) : nullptr)
		{
			// mAllRecipes by reflection: GetAllRecipes() is an inline field read that a game update could move.
			const FArrayProperty* AllProperty = FindFProperty<FArrayProperty>(AFGRecipeManager::StaticClass(), TEXT("mAllRecipes"));
			const FClassProperty* RecipeProperty = AllProperty ? CastField<FClassProperty>(AllProperty->Inner) : nullptr;
			bHaveManagerList = RecipeProperty != nullptr;
			if (RecipeProperty)
			{
				FScriptArrayHelper Helper(AllProperty, AllProperty->ContainerPtrToValuePtr<void>(RecipeManager));
				for (int32 Index = 0; Index < Helper.Num(); ++Index)
				{
					if (UClass* Recipe = Cast<UClass>(RecipeProperty->GetObjectPropertyValue(Helper.GetRawPtr(Index))))
					{
						Recipes.Add(Recipe);
						++FromManager;
					}
				}
			}
			else
			{
				UE_LOG(LogEasyDDConfig, Warning, TEXT("Auto-upload: AFGRecipeManager::mAllRecipes not found; protected defaults use the schematics only"));
			}
		}
		if (const AFGSchematicManager* SchematicManager = World ? AFGSchematicManager::Get(World) : nullptr)
		{
			TArray<TSubclassOf<UFGSchematic>> Schematics;
			SchematicManager->GetAllSchematics(Schematics);
			TArray<TSubclassOf<UFGRecipe>> Unlocked;
			bHaveSchematics = AppendSchematicRecipes(nullptr, Unlocked); // false only if the unlock type can't be read
			for (const TSubclassOf<UFGSchematic>& Schematic : Schematics)
			{
				AppendSchematicRecipes(Schematic, Unlocked);
			}
			FromSchematics = Unlocked.Num();
			Recipes.Append(Unlocked);
		}
		for (const TSubclassOf<UFGRecipe>& Recipe : Recipes)
		{
			if (!Recipe)
			{
				continue;
			}
			for (const FItemAmount& Amount : UFGRecipe::GetProducts(Recipe))
			{
				Result.Known.Add(Amount.ItemClass.Get());
			}
			for (const FItemAmount& Amount : UFGRecipe::GetIngredients(World, Recipe))
			{
				Result.Known.Add(Amount.ItemClass.Get());
			}
		}
		Result.Known.Remove(nullptr);
		// Built once per world, so a first try that catches one source still empty must not count: each source that exists
		// has to have recipes (dev.17 single player: 978 from the list, 1017 schematic unlocks).
		Result.bComplete = Result.Known.Num() > 0 && (!bHaveManagerList || FromManager > 0) && (!bHaveSchematics || FromSchematics > 0);

		TSet<const UClass*> Protected;
		int32 Equipment = 0, Ammo = 0, Consumables = 0;
		for (const UClass* Class : Result.Known)
		{
			if (!IsListableItem(Class) || !IsProtectedKind(Class))
			{
				continue;
			}
			Protected.Add(Class);
			if (Class->IsChildOf(UFGConsumableDescriptor::StaticClass()))
			{
				++Consumables;
			}
			else if (Class->IsChildOf(UFGEquipmentDescriptor::StaticClass()))
			{
				++Equipment;
			}
			else
			{
				++Ammo;
			}
			// What each piece of equipment uses: weapon ammo, jetpack fuels, chainsaw fuel, and its cost to use (filters).
			// Only equipment some recipe makes: unused equipment in the game files added Cable and Iron Screws.
			if (Class->IsChildOf(UFGEquipmentDescriptor::StaticClass()))
			{
				const TSubclassOf<AFGEquipment> EquipmentClass = UFGEquipmentDescriptor::GetEquipmentClass(TSubclassOf<UFGItemDescriptor>(const_cast<UClass*>(Class)));
				if (const UObject* Defaults = EquipmentClass ? EquipmentClass->GetDefaultObject() : nullptr)
				{
					Detail::CollectClasses(Defaults, TEXT("mAllowedAmmoClasses"), Protected);
					Detail::CollectClasses(Defaults, TEXT("mAllowedFuelTypes"), Protected, TEXT("mFuelTypeDesc"));
					Detail::CollectClasses(Defaults, TEXT("mFuelClass"), Protected);
					Detail::CollectClasses(Defaults, TEXT("mCostToUse"), Protected, TEXT("ItemClass"));
				}
			}
		}
		for (const UClass* Class : Protected)
		{
			if (IsListableItem(Class))
			{
				Result.Items.Add(TSubclassOf<UFGItemDescriptor>(const_cast<UClass*>(Class)));
			}
		}
		Result.Items.Sort([](const TSubclassOf<UFGItemDescriptor>& A, const TSubclassOf<UFGItemDescriptor>& B) { return A->GetName() < B->GetName(); });
		UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload protected defaults: %d items (%d equipment, %d ammo, %d healing/food, the rest used by equipment), ")
			TEXT("from %d items in %d recipes (%d from the recipe list, %d schematic recipe unlocks)%s"),
			Result.Items.Num(), Equipment, Ammo, Consumables, Result.Known.Num(), Recipes.Num(), FromManager, FromSchematics,
			Result.bComplete ? TEXT("") : TEXT("; no recipes yet, so this is tried again later"));
#if defined(EASYDD_DEV_SPIKE) && EASYDD_DEV_SPIKE
		// Dev only: the list itself, to compare machines (0.4.0-dev.16: a server built 62, single player 77).
		for (const TSubclassOf<UFGItemDescriptor>& Item : Result.Items)
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("Auto-upload protected default: %s"), *Item->GetName());
		}
#endif
		return Result;
	}

	bool IsAlwaysProtected(const FInventoryStack& Stack)
	{
		const UClass* Class = Stack.Item.GetItemClass();
		if (!Class)
		{
			return true;
		}
		if (Stack.Item.HasState())
		{
			return true;
		}
		return Class->IsChildOf(UFGEquipmentDescriptor::StaticClass()) && !Class->IsChildOf(UFGConsumableDescriptor::StaticClass());
	}
}
