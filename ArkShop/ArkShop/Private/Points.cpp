#include <Points.h>
#include <DBHelper.h>
#include "ArkShop.h"
#include "ShopLog.h"
#include "ArkShopUIHelper.h"

#include <limits>
#include <string>

namespace ArkShop::Points
{
	// Public functions

	bool AddPoints(int amount, uint64 steam_id)
	{
		if (amount <= 0)
			return false;

		const bool is_added = database->AddPoints(steam_id, amount);
		if (!is_added)
			return false;

		int points = GetPoints(steam_id);
		ArkShopUI::UpdatePoints(steam_id, points);

		AShooterPlayerController* player = ArkApi::GetApiUtils().FindPlayerFromSteamId(steam_id);
		if (player != nullptr)
			ArkApi::GetApiUtils().SendChatMessage(player, GetText("Sender"), *GetText("ReceivedPoints"), amount, GetPoints(steam_id));

		return true;
	}

	bool SpendPoints(int amount, uint64 steam_id)
	{
		if (amount <= 0)
			return false;

		const bool is_spend = database->SpendPoints(steam_id, amount);
		if (!is_spend)
			return false;

		int points = GetPoints(steam_id);
		ArkShopUI::UpdatePoints(steam_id, points);

		return true;
	}

	int GetPoints(uint64 steam_id)
	{
		return database->GetPoints(steam_id);
	}

	int GetTotalSpent(uint64 steam_id)
	{
		return database->GetTotalSpent(steam_id);
	}

	bool RefundPoints(int amount, uint64 steam_id)
	{
		if (amount <= 0 || !database)
			return false;

		if (!database->AddPoints(steam_id, amount))
			return false;

		// Exported: the points are back at this point, so nothing after it may throw into the caller
		try
		{
			database->AddTotalSpent(steam_id, -amount);
			ArkShopUI::UpdatePoints(steam_id, GetPoints(steam_id));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Refunded {} points to {}, but updating TotalSpent or the UI failed: {}", __FILE__, __FUNCTION__,
				amount, steam_id, exception.what());
		}

		return true;
	}

	bool SetPoints(uint64 steam_id, int new_amount)
	{
		const bool is_spend = database->SetPoints(steam_id, new_amount);
		if (!is_spend)
			return false;

		int points = GetPoints(steam_id);
		ArkShopUI::UpdatePoints(steam_id, points);

		return true;
	}

	// Chat callbacks

	// Message for a trade whose points couldn't be added to the receiver: the reason and whether the
	// points came back, in one line. {0} is the amount, {1} the receiver.
	FString TradeRefundText(bool refunded)
	{
		return refunded
			? GetText("TradeRefunded", "<RichColor Color=\"1, 0, 0, 1\">Couldn't send {0} points to {1}: the shop database couldn't be updated. Your {0} points were returned.</>")
			: GetText("TradeRefundFailed", "<RichColor Color=\"1, 0, 0, 1\">Couldn't send {0} points to {1}: the shop database couldn't be updated, and your {0} points couldn't be returned. Please tell an admin.</>");
	}

	/**
	 * \brief Moves the points of a trade. The sender's points are taken first, in one statement that checks the
	 * balance, so the same points can't be traded twice from two servers. If adding them to the receiver
	 * fails, they go back to the sender.
	 * \return True if the trade went through
	 */
	bool MoveTradePoints(AShooterPlayerController* sender, uint64 sender_steam_id, uint64 receiver_steam_id, int amount,
		const FString& receiver_name)
	{
		if (!SpendPoints(amount, sender_steam_id))
		{
			ArkApi::GetApiUtils().SendChatMessage(sender, GetText("Sender"), *GetText("NoPoints"));
			return false;
		}

		if (AddPoints(amount, receiver_steam_id))
			return true;

		const bool refunded = RefundPoints(amount, sender_steam_id);
		Log::GetLog()->error("({} {}) Couldn't add {} points to {}; {} {}", __FILE__, __FUNCTION__, amount, receiver_steam_id,
			refunded ? "refunded to" : "REFUND FAILED for", sender_steam_id);
		ArkApi::GetApiUtils().SendChatMessage(sender, GetText("Sender"), *TradeRefundText(refunded), amount, *receiver_name);
		return false;
	}

	/**
	 * \brief Send points to the other player (using character name)
	 */
	void Trade(AShooterPlayerController* player_controller, FString* message, EChatSendMode::Type /*unused*/)
	{
		const uint64 sender_steam_id = ArkApi::IApiUtils::GetSteamIdFromController(player_controller);

		if (DBHelper::IsPlayerExists(sender_steam_id))
		{
			TArray<FString> parsed;
			if (ArkApi::Tools::IsPluginLoaded("ArkShopUI") && !config["General"].value("UseOriginalTradeCommandWithUI", false))
			{
				message->ParseIntoArray(parsed, L" ", true);

				if (parsed.IsValidIndex(2))
				{
					uint64 receiver_steam_id;
					int amount;

					try
					{
						receiver_steam_id = std::stoull(*parsed[1]);
						amount = std::stoi(*parsed[2]);
					}
					catch (const std::exception& exception)
					{
						Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
						return;
					}

					if (amount <= 0)
					{
						return;
					}

					if (GetPoints(sender_steam_id) < amount)
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("NoPoints"));
						return;
					}

					if (receiver_steam_id == sender_steam_id)
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("CantGivePoints"));
						return;
					}

					if (!DBHelper::IsPlayerExists(receiver_steam_id))
					{
						return;
					}

					// The receiver is given by Steam ID here and may be offline: everything that needs their
					// controller has to cope with it being null
					AShooterPlayerController* receiver_player = ArkApi::GetApiUtils().FindPlayerFromSteamId(receiver_steam_id);
					const FString receiver_name = receiver_player != nullptr
						? ArkApi::GetApiUtils().GetCharacterName(receiver_player)
						: FString(std::to_string(receiver_steam_id));

					if (MoveTradePoints(player_controller, sender_steam_id, receiver_steam_id, amount, receiver_name))
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("SentPoints"), amount, *receiver_name);

						const FString sender_name = ArkApi::IApiUtils::GetCharacterName(player_controller);

						if (receiver_player != nullptr)
						{
							ArkApi::GetApiUtils().SendChatMessage(receiver_player, GetText("Sender"),
								*GetText("GotPoints"), amount, *sender_name);
						}

						const FString receiver_steam_name = receiver_player != nullptr
							? ArkApi::IApiUtils::GetSteamName(receiver_player)
							: receiver_name;

						const std::wstring log = fmt::format(TEXT("[{}] {}({}) Traded points with: {}({}) Amount: {}"),
							*ArkShop::SetMapName(),
							*ArkApi::IApiUtils::GetSteamName(player_controller), sender_steam_id,
							*receiver_steam_name, receiver_steam_id,
							amount);

						ShopLog::GetLog()->info(ArkApi::Tools::Utf8Encode(log));
						ArkShop::PostToDiscord(log);
					}
				}
			}
			else
			{
				message->ParseIntoArray(parsed, L"'", true);

				if (parsed.IsValidIndex(2))
				{
					const FString receiver_name = parsed[1];

					int amount;

					try
					{
						amount = std::stoi(*parsed[2]);
					}
					catch (const std::exception& exception)
					{
						Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
						return;
					}

					if (amount <= 0)
					{
						return;
					}

					if (GetPoints(sender_steam_id) < amount)
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("NoPoints"));
						return;
					}

					TArray<AShooterPlayerController*> receiver_players = ArkApi::GetApiUtils().
						FindPlayerFromCharacterName(receiver_name, ESearchCase::IgnoreCase, false);

					if (receiver_players.Num() > 1)
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("FoundMorePlayers"));
						return;
					}

					if (receiver_players.Num() < 1)
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("NoPlayer"));
						return;
					}

					AShooterPlayerController* receiver_player = receiver_players[0];

					const uint64 receiver_steam_id = ArkApi::IApiUtils::GetSteamIdFromController(receiver_player);
					if (receiver_steam_id == sender_steam_id)
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("CantGivePoints"));
						return;
					}

					if (DBHelper::IsPlayerExists(receiver_steam_id) &&
						MoveTradePoints(player_controller, sender_steam_id, receiver_steam_id, amount, receiver_name))
					{
						ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
							*GetText("SentPoints"), amount, *receiver_name);

						const FString sender_name = ArkApi::IApiUtils::GetCharacterName(player_controller);

						ArkApi::GetApiUtils().SendChatMessage(receiver_player, GetText("Sender"),
							*GetText("GotPoints"), amount, *sender_name);

						const std::wstring log = fmt::format(TEXT("[{}] {}({}) Traded points with: {}({}) Amount: {}"),
							*ArkShop::SetMapName(),
							*ArkApi::IApiUtils::GetSteamName(player_controller), sender_steam_id,
							*ArkApi::IApiUtils::GetSteamName(receiver_player), receiver_steam_id,
							amount);

						ShopLog::GetLog()->info(ArkApi::Tools::Utf8Encode(log));
						ArkShop::PostToDiscord(log);
					}
				}
				else
				{
					ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("TradeUsage"));
				}
			}
		}
	}

	void PrintPoints(AShooterPlayerController* player_controller, FString* /*unused*/, EChatSendMode::Type /*unused*/)
	{
		const uint64 steam_id = ArkApi::IApiUtils::GetSteamIdFromController(player_controller);

		if (DBHelper::IsPlayerExists(steam_id))
		{
			int points = GetPoints(steam_id);

			if (ArkApi::Tools::IsPluginLoaded("ArkShopUI"))
			{
				ArkShopUI::UpdatePoints(steam_id, points);
				return;
			}

			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("HavePoints"), points);
		}
	}

	// Callbacks

	bool AddPointsCbk(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(2))
		{
			uint64 steam_id;
			int amount;

			try
			{
				steam_id = std::stoull(*parsed[1]);
				amount = std::stoi(*parsed[2]);
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
				return false;
			}

			return DBHelper::IsPlayerExists(steam_id) && AddPoints(amount, steam_id);
		}

		return false;
	}

	bool SetPointsCbk(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(2))
		{
			uint64 steam_id;
			int amount;

			try
			{
				steam_id = std::stoull(*parsed[1]);
				amount = std::stoi(*parsed[2]);
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
				return false;
			}

			// A balance below zero is never valid
			if (amount < 0)
				return false;

			return DBHelper::IsPlayerExists(steam_id) && SetPoints(steam_id, amount);
		}

		return false;
	}

	bool ChangePointsAmountCbk(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(2))
		{
			uint64 steam_id;
			int amount;

			try
			{
				steam_id = std::stoull(*parsed[1]);
				amount = std::stoi(*parsed[2]);
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
				return false;
			}

			// -INT_MIN doesn't fit in an int
			if (amount == (std::numeric_limits<int>::min)())
				return false;

			// A negative amount is taken only if the balance covers it (SpendPoints checks in the same statement)
			if (DBHelper::IsPlayerExists(steam_id))
			{
				return amount >= 0
					? AddPoints(amount, steam_id)
					: SpendPoints(std::abs(amount), steam_id);
			}
		}

		return false;
	}

	int GetPlayerPointsCbk(const FString& cmd)
	{
		TArray<FString> parsed;
		cmd.ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			uint64 steam_id;

			try
			{
				steam_id = std::stoull(*parsed[1]);
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->error("({} {}) Parsing error {}", __FILE__, __FUNCTION__, exception.what());
				return -1;
			}

			if (DBHelper::IsPlayerExists(steam_id))
			{
				return GetPoints(steam_id);
			}
		}

		return -1;
	}

	// Console commands

	void AddPointsCmd(APlayerController* player_controller, FString* cmd, bool /*unused*/)
	{
		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const bool succeeded = AddPointsCbk(*cmd);
		if (succeeded)
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Successfully added points");
		}
		else
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Couldn't add points");
		}
	}

	void SetPointsCmd(APlayerController* player_controller, FString* cmd, bool /*unused*/)
	{
		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const bool succeeded = SetPointsCbk(*cmd);
		if (succeeded)
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Successfully set points");
		}
		else
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Couldn't set points");
		}
	}

	void ChangePointsAmountCmd(APlayerController* player_controller, FString* cmd, bool /*unused*/)
	{
		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const bool succeeded = ChangePointsAmountCbk(*cmd);
		if (succeeded)
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Successfully set points");
		}
		else
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Couldn't set points");
		}
	}

	/**
	 * \brief Reset points for all players
	 */
	void ResetPointsCmd(APlayerController* player_controller, FString* cmd, bool /*unused*/)
	{
		TArray<FString> parsed;
		cmd->ParseIntoArray(parsed, L" ", true);

		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		if (parsed.IsValidIndex(1))
		{
			if (parsed[1].ToString() == "confirm")
			{
				database->DeleteAllPoints();

				ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green,
					"Successfully reset points");
			}
		}
		else
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Yellow,
				"You are going to reset points for ALL players\nType 'ResetPoints confirm' in console if you want to continue");
		}
	}

	void GetPlayerPointsCmd(APlayerController* player_controller, FString* cmd, bool /*unused*/)
	{
		auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

		const int points = GetPlayerPointsCbk(*cmd);
		if (points != -1)
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Player has {} points",
				points);
		}
		else
		{
			ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Couldn't get points amount");
		}
	}

	// Rcon callbacks

	void AddPointsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
	{
		FString reply;

		const bool succeeded = AddPointsCbk(rcon_packet->Body);
		if (succeeded)
		{
			reply = "Successfully added points\n";
		}
		else
		{
			reply = "Couldn't add points\n";
		}

		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	void SetPointsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
	{
		FString reply;

		const bool succeeded = SetPointsCbk(rcon_packet->Body);
		if (succeeded)
		{
			reply = "Successfully set points\n";
		}
		else
		{
			reply = "Couldn't set points\n";
		}

		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	void ChangePointsAmountRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
	{
		FString reply;

		const bool succeeded = ChangePointsAmountCbk(rcon_packet->Body);
		if (succeeded)
		{
			reply = "Successfully set points\n";
		}
		else
		{
			reply = "Couldn't set points\n";
		}

		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	void GetPlayerPointsRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
	{
		FString reply;

		const int points = GetPlayerPointsCbk(rcon_packet->Body);
		if (points != -1)
		{
			reply = FString::Format("Player has {} points\n", points);
		}
		else
		{
			reply = "Couldn't get points amount\n";
		}

		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
	}

	void Init()
	{
		auto& commands = ArkApi::GetCommands();

		commands.AddChatCommand(GetText("PointsCmd"), ArkShop::Guard(&PrintPoints, "PrintPoints"));
		commands.AddChatCommand(GetText("TradeCmd"), ArkShop::Guard(&Trade, "Trade"));

		commands.AddConsoleCommand("AddPoints", ArkShop::Guard(&AddPointsCmd, "AddPointsCmd"));
		commands.AddConsoleCommand("SetPoints", ArkShop::Guard(&SetPointsCmd, "SetPointsCmd"));
		commands.AddConsoleCommand("ChangePoints", ArkShop::Guard(&ChangePointsAmountCmd, "ChangePointsAmountCmd"));
		commands.AddConsoleCommand("GetPlayerPoints", ArkShop::Guard(&GetPlayerPointsCmd, "GetPlayerPointsCmd"));
		commands.AddConsoleCommand("ResetPoints", ArkShop::Guard(&ResetPointsCmd, "ResetPointsCmd"));

		commands.AddRconCommand("AddPoints", ArkShop::Guard(&AddPointsRcon, "AddPointsRcon"));
		commands.AddRconCommand("SetPoints", ArkShop::Guard(&SetPointsRcon, "SetPointsRcon"));
		commands.AddRconCommand("ChangePoints", ArkShop::Guard(&ChangePointsAmountRcon, "ChangePointsAmountRcon"));
		commands.AddRconCommand("GetPlayerPoints", ArkShop::Guard(&GetPlayerPointsRcon, "GetPlayerPointsRcon"));
	}

	void Unload()
	{
		auto& commands = ArkApi::GetCommands();

		commands.RemoveChatCommand(GetText("PointsCmd"));
		commands.RemoveChatCommand(GetText("TradeCmd"));

		commands.RemoveConsoleCommand("AddPoints");
		commands.RemoveConsoleCommand("SetPoints");
		commands.RemoveConsoleCommand("ChangePoints");
		commands.RemoveConsoleCommand("GetPlayerPoints");
		commands.RemoveConsoleCommand("ResetPoints");

		commands.RemoveRconCommand("AddPoints");
		commands.RemoveRconCommand("SetPoints");
		commands.RemoveRconCommand("ChangePoints");
		commands.RemoveRconCommand("GetPlayerPoints");
	}
} // namespace Points // namespace ArkShop