#pragma once

#include "../hdr/sqlite_modern_cpp.h"

#include <Tools.h>

#include <filesystem>
#include <system_error>

#include "IDatabase.h"
#include "../ArkShop.h"

class SqlLite : public IDatabase
{
public:
	explicit SqlLite(const std::string& path)
		: db_path_(path.empty()
			? ArkApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/ArkShop/ArkShop.db"
			: path),
		db_(db_path_)
	{
		try
		{
			//db_ << "PRAGMA journal_mode=WAL;";

			db_ << "create table if not exists Players ("
				"Id integer primary key autoincrement not null,"
				"SteamId integer default 0,"
				"Kits text default '{}',"
				"Points integer default 0,"
				"TotalSpent integer default 0"
				");";

			RemoveDuplicatePlayers();
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}
	}

	bool TryAddNewPlayer(uint64 steam_id) override
	{
		try
		{
			// OR IGNORE with the unique index: the spawn hook calls this on every spawn, and without the index
			// each spawn added another row for the same player
			db_ << "INSERT OR IGNORE INTO Players (SteamId) VALUES (?);"
				<< steam_id;
			return true;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool IsPlayerExists(uint64 steam_id) override
	{
		int count = 0;

		try
		{
			db_ << "SELECT count(1) FROM Players WHERE SteamId = ?;" << steam_id >> count;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return count != 0;
	}

	std::string GetPlayerKits(uint64 steam_id) override
	{
		std::string kits_config;
		return TryGetPlayerKits(steam_id, kits_config) ? kits_config : "{}";
	}

	bool TryGetPlayerKits(uint64 steam_id, std::string& kits_config) override
	{
		bool found = false;

		try
		{
			db_ << "SELECT Kits FROM Players WHERE SteamId = ?;" << steam_id
				>> [&](std::unique_ptr<std::string> kits)
				{
					found = true;
					kits_config = kits && !kits->empty() ? *kits : "{}";
				};
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return found;
	}

	bool UpdatePlayerKits(uint64 steam_id, const std::string& kits_data) override
	{
		try
		{
			db_ << "UPDATE Players SET Kits = ? WHERE SteamId = ?;" << kits_data << steam_id;
			return true;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool DeleteAllKits() override
	{
		try
		{
			db_ << "UPDATE Players SET Kits = \"{}\";";
			return true;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	int GetPoints(uint64 steam_id) override
	{
		int points = 0;

		try
		{
			db_ << "SELECT Points FROM Players WHERE SteamId = ?;" << steam_id >> points;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}

		return points;
	}

	bool SetPoints(uint64 steam_id, int amount) override
	{
		try
		{
			db_ << "UPDATE Players SET Points = ? WHERE SteamId = ?;" << amount << steam_id;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return true;
	}

	bool AddPoints(uint64 steam_id, int amount) override
	{
		if (amount < 0)
			return false;

		try
		{
			db_ << "UPDATE Players SET Points = Points + ? WHERE SteamId = ?;" << amount << steam_id;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return true;
	}

	bool SpendPoints(uint64 steam_id, int amount) override
	{
		if (amount < 0)
			return false;

		try
		{
			// Only if the balance covers it, in one statement, so the balance can't go negative
			db_ << "UPDATE Players SET Points = Points - ? WHERE SteamId = ? AND Points >= ?;" << amount << steam_id << amount;
			if (sqlite3_changes(db_.connection().get()) < 1)
				return false;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		// SQLite never counted TotalSpent; count it as the MySQL backend does
		AddTotalSpent(steam_id, amount);
		return true;
	}

	bool AddTotalSpent(uint64 steam_id, int amount) override
	{
		// Negative for a refund; never below 0. (This used to overwrite the total instead of adding to it.)
		if (amount == 0)
			return true;

		try
		{
			db_ << "UPDATE Players SET TotalSpent = MAX(TotalSpent + ?, 0) WHERE SteamId = ?;" << amount << steam_id;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}

		return true;
	}

	int GetTotalSpent(uint64 steam_id) override
	{
		int points = 0;

		try
		{
			db_ << "SELECT TotalSpent FROM Players WHERE SteamId = ?;" << steam_id >> points;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}

		return points;
	}

	bool DeleteAllPoints() override
	{
		try
		{
			db_ << "UPDATE Players SET Points = 0;";
			return true;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

private:
	/**
	 * \brief Older versions had no unique index on SteamId, so every spawn added a row for the player. Keeps the
	 * first row of each player (the one reads returned), after copying the database file, then adds the index.
	 */
	void RemoveDuplicatePlayers()
	{
		int duplicates = 0;
		db_ << "SELECT COUNT(*) - COUNT(DISTINCT SteamId) FROM Players;" >> duplicates;

		if (duplicates > 0)
		{
			const std::string backup_path = db_path_ + ".before-dedupe";
			std::error_code error;
			std::filesystem::copy_file(db_path_, backup_path, std::filesystem::copy_options::overwrite_existing, error);
			if (error)
			{
				Log::GetLog()->critical("({} {}) {} duplicate player rows found, but the database couldn't be copied to {} ({}); "
					"leaving them", __FILE__, __FUNCTION__, duplicates, backup_path, error.message());
				return;
			}

			db_ << "DELETE FROM Players WHERE Id NOT IN (SELECT MIN(Id) FROM Players GROUP BY SteamId);";
			Log::GetLog()->warn("Removed {} duplicate player rows; the database before this is in {}", duplicates, backup_path);
		}

		db_ << "CREATE UNIQUE INDEX IF NOT EXISTS Players_SteamId ON Players (SteamId);";
	}

	std::string db_path_;

	sqlite::database db_;
};
