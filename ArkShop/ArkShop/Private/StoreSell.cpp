#include "Registrations.h"
#include "StoreSell.h"

#include <Points.h>

#include "ArkShop.h"
#include "DBHelper.h"
#include "ShopLog.h"
#include "ArkShopUIHelper.h"

namespace ArkShop::StoreSell
{
	FString GetItemBlueprint(UPrimalItem* item)
	{
		if (item != nullptr)
		{
			FString path_name;
			item->ClassField()->GetDefaultObject(true)->GetFullName(&path_name, nullptr);

			if (int find_index = 0; path_name.FindChar(' ', find_index))
			{
				path_name = "Blueprint'" + path_name.Mid(find_index + 1,
					path_name.Len() - (find_index + (path_name.EndsWith(
						"_C", ESearchCase::
						CaseSensitive)
						? 3
						: 1))) + "'";
				return path_name.Replace(L"Default__", L"", ESearchCase::CaseSensitive);
			}
		}

		return FString("");
	}

	namespace
	{
		struct Stack
		{
			FItemNetID id;
			int quantity;
		};

		struct DeleteItemSnapshot
		{
			void operator()(FItemNetInfo* snapshot) const noexcept
			{
				// The API exposes FItemNetInfo as an opaque buffer without its native destructor.
				try
				{
					snapshot->CustomItemNameField().Empty();
					snapshot->CustomItemDescriptionField().Empty();
					snapshot->SteamUserItemIDField().Empty();
					snapshot->CrafterCharacterNameField().Empty();
					snapshot->CrafterTribeNameField().Empty();
					snapshot->CustomItemDatasField().Empty();
					snapshot->CustomItemColorsField().Empty();
					snapshot->CustomResourceRequirementsField().Empty();
					snapshot->EggDinoAncestorsField().Empty();
					snapshot->EggDinoAncestorsMaleField().Empty();
				}
				catch (...)
				{
					Log::GetLog()->error("ArkShop couldn't release the sold-item snapshot");
				}
				delete snapshot;
			}
		};

		struct SoldStack
		{
			Stack original;
			int take;
			std::unique_ptr<FItemNetInfo, DeleteItemSnapshot> snapshot;
		};

		bool SameId(const FItemNetID& first, const FItemNetID& second)
		{
			return first.ItemID1 == second.ItemID1 && first.ItemID2 == second.ItemID2;
		}

		void SetStackQuantity(UPrimalInventoryComponent* inventory, UPrimalItem* item, int quantity)
		{
			item->SetQuantity(quantity, true);
			inventory->NotifyClientsItemStatus(item, false, false, true, false, false, nullptr, nullptr, false, false, true);
		}

		bool MatchesReward(UPrimalItem* item, const ResolvedItem& reward)
		{
			return item && item->ClassField() == reward.item_class && item->bIsBlueprint()() == reward.force_blueprint;
		}

		long long CountReward(UPrimalInventoryComponent* inventory, const ResolvedItem& reward)
		{
			long long quantity = 0;
			for (auto* item : inventory->InventoryItemsField())
			{
				if (MatchesReward(item, reward))
					quantity += item->GetItemQuantity();
			}
			return quantity;
		}

		bool RemoveRewardAdditions(UPrimalInventoryComponent* inventory, const std::vector<ResolvedItem>& rewards,
			const std::vector<Stack>& original)
		{
			std::vector<Stack> added;
			for (auto* item : inventory->InventoryItemsField())
			{
				if (!std::any_of(rewards.begin(), rewards.end(), [item](const ResolvedItem& reward) { return MatchesReward(item, reward); }))
					continue;
				const auto id = item->ItemIDField();
				const auto before = std::find_if(original.begin(), original.end(),
					[&id](const Stack& stack) { return SameId(stack.id, id); });
				const int prior = before == original.end() ? 0 : before->quantity;
				if (item->GetItemQuantity() > prior)
					added.push_back({id, prior});
			}
			bool restored = true;
			for (auto& reward : added)
			{
				if (reward.quantity == 0)
				{
					inventory->RemoveItem(&reward.id, false, false, true, false);
					restored = (inventory->FindItem(&reward.id, false, true, nullptr) == nullptr) && restored;
				}
				else if (auto* item = inventory->FindItem(&reward.id, false, true, nullptr))
				{
					SetStackQuantity(inventory, item, reward.quantity);
					restored = (item->GetItemQuantity() == reward.quantity) && restored;
				}
			}
			return restored;
		}

		bool RestoreSoldItems(UPrimalInventoryComponent* inventory, AShooterCharacter* character, std::vector<SoldStack>& stacks)
		{
			bool restored = true;
			for (auto& stack : stacks)
			{
				if (auto* item = inventory->FindItem(&stack.original.id, false, true, nullptr))
				{
					if (item->GetItemQuantity() != stack.original.quantity)
						SetStackQuantity(inventory, item, stack.original.quantity);
					restored = (item->GetItemQuantity() == stack.original.quantity) && restored;
				}
				else
				{
					auto* replacement = inventory->AddItem(stack.snapshot.get(), false, false, true, nullptr, true,
						true, false, character, true, true);
					if (!replacement)
					{
						auto* dropped = UPrimalInventoryComponent::StaticDropItem(character, stack.snapshot.get(),
							nullptr, nullptr, false, nullptr, nullptr, true, false, false, true, nullptr, nullptr, nullptr, 0.f);
						restored = (dropped != nullptr) && restored;
					}
					else
					{
						restored = (replacement->GetItemQuantity() == stack.original.quantity) && restored;
					}
				}
			}
			return restored;
		}
	}

	bool SellItem(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		uint64 steam_id,
		int amount)
	{
		if (!IsAmountAllowed(player_controller, amount))
		{
			return false;
		}

		// Items given in exchange ("Gives", same fields as a shop item's "Items"), resolved before anything
		// is taken. "Give" is accepted too.
		const char* gives_key = item_entry.find("Gives") != item_entry.end() ? "Gives" : "Give";
		std::vector<ResolvedItem> gives;
		if (!ResolveItems(player_controller, item_entry, gives_key, amount, gives))
		{
			return false;
		}

		// Console commands run once per unit sold ("Commands", same fields as a command shop item: Command,
		// ExecuteAsAdmin, placeholders {steamid} {playerid} {tribeid}), formatted before anything is taken
		std::vector<ShopCommand> commands;
		if (!BuildCommands(player_controller, steam_id, item_entry, "Commands", commands))
		{
			return false;
		}

		if (std::any_of(commands.begin(), commands.end(), [](const ShopCommand& command) { return command.expected_output.IsEmpty(); }))
		{
			Log::GetLog()->error("ArkShop sale command requires an ExpectedOutput that confirms its reward");
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		// Points paid out, in 64-bit so a large amount can't wrap around. May be 0 when the sale gives items
		// or runs commands instead.
		int price;
		if (!MultiplyAmount(item_entry.value("Price", 1), amount, price) || price < 0 ||
			(price == 0 && gives.empty() && commands.empty()))
		{
			return false;
		}

		const FString blueprint = FString(item_entry.value("Blueprint", "").c_str());
		int needed_amount;
		if (!MultiplyAmount(item_entry.value("Amount", 1), amount, needed_amount) || needed_amount <= 0)
		{
			return false;
		}

		AShooterCharacter* character = player_controller->GetPlayerCharacter();
		if (character == nullptr)
		{
			return false;
		}

		UPrimalInventoryComponent* inventory = character->MyInventoryComponentField();
		if (inventory == nullptr)
		{
			return false;
		}

		int remaining = needed_amount;
		std::vector<SoldStack> sold;
		for (auto* item : inventory->InventoryItemsField())
		{
			if (!item || !item->ClassField() || !item->bAllowRemovalFromInventory()() || item->bIsEngram()()
				|| GetItemBlueprint(item) != blueprint)
				continue;

			const int quantity = item->GetItemQuantity();
			if (quantity <= 0)
				continue;
			const int take = (std::min)(remaining, quantity);
			sold.push_back({{item->ItemIDField(), quantity}, take, {}});
			remaining -= take;
			if (remaining == 0)
				break;
		}
		if (remaining != 0)
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("NotEnoughItems"),
				needed_amount - remaining, needed_amount);
			return false;
		}

		std::vector<Stack> before_rewards;
		bool giving_rewards = false;
		std::size_t attempted = 0;
		try
		{
			for (auto& stack : sold)
			{
				auto* item = inventory->FindItem(&stack.original.id, false, true, nullptr);
				if (!item || item->GetItemQuantity() != stack.original.quantity)
					throw std::runtime_error("sold stack changed before removal");
				stack.snapshot.reset(new FItemNetInfo{});
				if (!item->GetItemNetInfo(stack.snapshot.get(), false))
					throw std::runtime_error("couldn't capture the sold item for recovery");
				++attempted;
				if (stack.take == stack.original.quantity)
				{
					if (!inventory->RemoveItem(&stack.original.id, false, false, true, true)
						|| inventory->FindItem(&stack.original.id, false, true, nullptr))
						throw std::runtime_error("couldn't remove a sold stack");
				}
				else
				{
					SetStackQuantity(inventory, item, stack.original.quantity - stack.take);
					if (item->GetItemQuantity() != stack.original.quantity - stack.take)
						throw std::runtime_error("couldn't remove the sold quantity");
				}
			}

			for (auto* item : inventory->InventoryItemsField())
			{
				if (item)
					before_rewards.push_back({item->ItemIDField(), item->GetItemQuantity()});
			}
			giving_rewards = true;
			for (const auto& reward : gives)
			{
				const auto prior = CountReward(inventory, reward);
				GiveItems(inventory, {reward});
				if (CountReward(inventory, reward) - prior != reward.total_amount)
					throw std::runtime_error("couldn't deliver the full item reward");
			}

			for (int i = 0; i < amount && !commands.empty(); ++i)
			{
				if (!RunCommands(player_controller, commands, true))
					throw std::runtime_error("a sale command didn't confirm its reward");
			}

			if (price > 0 && !database->AddPoints(steam_id, price))
				throw std::runtime_error("couldn't credit the sale points");
		}
		catch (...)
		{
			auto failure = std::current_exception();
			bool rewards_removed = false;
			bool items_restored = false;
			try
			{
				rewards_removed = !giving_rewards || RemoveRewardAdditions(inventory, gives, before_rewards);
			}
			catch (...)
			{
				// Still restore the sold items if reward cleanup failed.
			}
			try
			{
				sold.resize(attempted);
				items_restored = RestoreSoldItems(inventory, character, sold);
			}
			catch (...)
			{
				// Report failures to recover the inventory explicitly.
			}
			std::string reason = "unknown error";
			try { std::rethrow_exception(failure); }
			catch (const std::exception& error) { reason = error.what(); }
			catch (...) {}
			ShopLog::GetLog()->error("ArkShop sale failed for {} ({}, quantity {}): {}. Items recovered: {}. Reward items removed: {}.",
				steam_id, blueprint.ToString(), needed_amount, reason, items_restored, rewards_removed);
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("SaleFailed",
				"Your sale could not be completed. Check your inventory and points before retrying, and contact an admin if anything is missing."));
			return false;
		}

		if (price > 0)
		{
			try
			{
				const int points = Points::GetPoints(steam_id);
				ArkShopUI::UpdatePoints(steam_id, points);
				ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("ReceivedPoints"), price, points);
			}
			catch (...)
			{
				Log::GetLog()->error("ArkShop committed a sale but couldn't report the new points total");
			}
		}
		ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("SoldItems"));
		return true;
	}

	bool Sell(AShooterPlayerController* player_controller, const FString& item_id, int amount)
	{
		if (ArkApi::IApiUtils::IsPlayerDead(player_controller))
		{
			return false;
		}

		if (amount <= 0)
		{
			amount = 1;
		}

		bool success = false;

		const uint64 steam_id = ArkApi::IApiUtils::GetSteamIdFromController(player_controller);

		if (DBHelper::IsPlayerExists(steam_id))
		{
			auto items_list = config.value("SellItems", nlohmann::json::object());

			auto item_entry_iter = items_list.find(item_id.ToString());
			if (item_entry_iter == items_list.end())
			{
				ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("WrongId"));
				return false;
			}

			auto item_entry = item_entry_iter.value();

			const std::string type = item_entry.value("Type", "");

			if (type == "item")
			{
				success = SellItem(player_controller, item_entry, steam_id, amount);
			}

			if (success)
			{
				const std::wstring log = fmt::format(TEXT("[{}] {}({}) Sold item: '{}' Amount: {}"),
					*ArkShop::SetMapName(),
					*ArkApi::IApiUtils::GetSteamName(player_controller), steam_id,
					*item_id,
					amount);

				ShopLog::GetLog()->info(ArkApi::Tools::Utf8Encode(log));
				ArkShop::PostToDiscord(log);
			}
		}

		return success;
	}

	// Chat callbacks

	void ChatSell(AShooterPlayerController* player_controller, FString* message, EChatSendMode::Type /*unused*/)
	{
		// Same checks as /buy and /kit: store closed, unconscious, carried, handcuffed, under a Noglin
		if (!IsStoreEnabled(player_controller))
			return;

		if (ShouldPreventStoreUse(player_controller))
			return;

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			int amount = 0;

			if (parsed.IsValidIndex(2))
			{
				try
				{
					amount = std::stoi(*parsed[2]);
				}
				catch (const std::exception& exception)
				{
					Log::GetLog()->warn("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
					return;
				}
			}

			Sell(player_controller, parsed[1], amount);
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("SellUsage"));
		}
	}

	void ShowItems(AShooterPlayerController* player_controller, FString* message, EChatSendMode::Type /*unused*/)
	{
		if (ArkApi::Tools::IsPluginLoaded("ArkShopUI"))
			return;

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		int page = 0;

		if (parsed.IsValidIndex(1))
		{
			try
			{
				page = std::stoi(*parsed[1]) - 1;
			}
			catch (const std::exception&)
			{
				return;
			}
		}

		if (page < 0)
		{
			return;
		}

		auto items_list = config.value("SellItems", nlohmann::json::object());

		const int items_per_page = GetItemsPerPage();
		const float display_time = config["General"].value("ShopDisplayTime", 15.0f);
		const float text_size = config["General"].value("ShopTextSize", 1.3f);

		// 64-bit: a large page number used to wrap around
		const long long start_index_64 = static_cast<long long>(page) * items_per_page;
		if (start_index_64 >= static_cast<long long>(items_list.size()))
		{
			return;
		}

		auto start = items_list.begin();
		const size_t start_index = static_cast<size_t>(start_index_64);
		advance(start, start_index);

		FString store_str = "";

		for (auto iter = start; iter != items_list.end(); ++iter)
		{
			const size_t i = distance(items_list.begin(), iter);
			if (i == start_index + items_per_page)
			{
				break;
			}

			auto item = iter.value();

			const int price = item.value("Price", 0);
			const std::string type = item.value("Type", "");
			const std::wstring description = ArkApi::Tools::Utf8Decode(item.value("Description", "No description"));

			store_str += FString::Format(*GetText("StoreListItem"), i + 1, description,
				ArkApi::Tools::Utf8Decode(iter.key()),
				price);
		}

		ArkApi::GetApiUtils().SendNotification(player_controller, FColorList::White, text_size, display_time, nullptr,
			*store_str);
	}

	// Console callbacks

	void ListInvItemsCmd(APlayerController* controller, FString* /*cmd*/, bool /*unused*/)
	{
		const auto shooter_controller = static_cast<AShooterPlayerController*>(controller);
		AShooterCharacter* character = shooter_controller->GetPlayerCharacter();
		if (!character)
		{
			return;
		}

		UPrimalInventoryComponent* inventory = character->MyInventoryComponentField();
		if (!inventory)
		{
			return;
		}

		TArray<UPrimalItem*> items = inventory->InventoryItemsField();
		for (UPrimalItem* item : items)
		{
			if (item->ClassField() != nullptr)
			{
				const FString item_bp = GetItemBlueprint(item);
				Log::GetLog()->info(item_bp.ToString());
			}
		}
	}

	void Init()
	{
		Registrations::Chat(GetText("SellCmd"), ArkShop::Guard(&ChatSell, "ChatSell"));
		Registrations::Chat(GetText("ShopSellCmd"), ArkShop::Guard(&ShowItems, "ShowItems"));

		Registrations::Console(L"ListInvItems", ArkShop::Guard(&ListInvItemsCmd, "ListInvItemsCmd"));
	}

} // namespace StoreSell // namespace ArkShop
