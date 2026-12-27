#include "EasyDDInventory.h"

#include "EasyDDLayoutGuard.h"
#include "FGCharacterPlayer.h"
#include "FGInventoryComponent.h"
#include "UObject/UnrealType.h"

namespace EasyDD::Inventory::Detail // named, not anonymous: unity builds merge this file with others that have their own helpers
{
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

	const FArrayProperty* StacksProperty()
	{
		static const FArrayProperty* Property = FindFProperty<FArrayProperty>(UFGInventoryComponent::StaticClass(), TEXT("mInventoryStacks"));
		return Property;
	}
}

namespace EasyDD::Inventory
{
	bool TypesMatch()
	{
		// FInventoryItem's fields are private, so only its size can be compared; a moved field changes it in practice.
		static const bool bMatches =
			Layout::Matches(FInventoryItem::StaticStruct(), sizeof(FInventoryItem), {}, TEXT("Easy DD Config (inventory access)"))
			&& Layout::Matches(FInventoryStack::StaticStruct(), sizeof(FInventoryStack),
				{ EASYDD_FIELD(FInventoryStack, Item), EASYDD_FIELD(FInventoryStack, NumItems) }, TEXT("Easy DD Config (inventory access)"))
			&& Detail::StacksProperty() != nullptr;
		return bMatches;
	}

	int32 NumSlots(const UFGInventoryComponent* Inventory)
	{
		const FArrayProperty* Property = Detail::StacksProperty();
		if (!Inventory || !Property)
		{
			return INDEX_NONE;
		}
		FScriptArrayHelper Helper(Property, Property->ContainerPtrToValuePtr<void>(Inventory));
		return Helper.Num();
	}

	bool GetStack(const UFGInventoryComponent* Inventory, const int32 Index, FInventoryStack& OutStack)
	{
		const int32 Slots = NumSlots(Inventory);
		if (Index < 0 || Index >= Slots)
		{
			return false;
		}
		return Inventory->GetStackFromIndex(Index, OutStack) && OutStack.HasItems();
	}

	UFGInventoryComponent* PlayerMain(const AFGCharacterPlayer* Player)
	{
		return Detail::GetObjectProperty<UFGInventoryComponent>(Player, TEXT("mInventory"));
	}

	UFGInventoryComponent* PlayerUpload(const AFGCharacterPlayer* Player)
	{
		return Detail::GetObjectProperty<UFGInventoryComponent>(Player, TEXT("mUploadInventory"));
	}
}
