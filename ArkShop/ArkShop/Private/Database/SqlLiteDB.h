#pragma once

#include "../hdr/sqlite_modern_cpp.h"

#include <Tools.h>

#include <filesystem>
#include <limits>
#include <mutex>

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
		db_ << "create table if not exists Players ("
			"Id integer primary key autoincrement not null,"
			"SteamId integer not null default 0,"
			"Kits text default '{}',"
			"Points integer default 0,"
			"TotalSpent integer default 0"
			");";
		MigratePlayers();
	}

	bool TryAddNewPlayer(uint64 steam_id) override
	{
		try
		{
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
			db_ << "UPDATE Players SET Points = Points + ? WHERE SteamId = ? AND Points <= ?;"
				<< amount << steam_id << ((std::numeric_limits<int>::max)() - amount);
			return sqlite3_changes(db_.connection().get()) == 1;
		}
		catch (const sqlite::sqlite_exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool SpendPoints(uint64 steam_id, int amount) override
	{
		if (amount < 0)
			return false;
		try
		{
			std::lock_guard<std::mutex> lock(db_mutex_);
			return Debit(steam_id, amount);
		}
		catch (const std::exception& error)
		{
			Log::GetLog()->error("ArkShop debit failed: {}", error.what());
			return false;
		}
	}

	TransferResult TransferPoints(uint64 sender, uint64 recipient, int amount) override
	{
		if (amount <= 0 || sender == recipient)
			return TransferResult::Failed;

		std::lock_guard<std::mutex> lock(db_mutex_);
		try
		{
			Transaction transaction(db_.connection().get());
			if (!Debit(sender, amount))
				return TransferResult::InsufficientPoints;

			db_ << "UPDATE Players SET Points = Points + ? WHERE SteamId = ? AND Points <= ?;"
				<< amount << recipient << ((std::numeric_limits<int>::max)() - amount);
			if (sqlite3_changes(db_.connection().get()) != 1)
				return TransferResult::Failed;
			transaction.Commit();
			return TransferResult::Success;
		}
		catch (const std::exception& error)
		{
			Log::GetLog()->error("ArkShop trade failed: {}", error.what());
			return TransferResult::Failed;
		}
	}

	bool AddTotalSpent(uint64 steam_id, int amount) override
	{
		// Negative for a refund; never below 0. (This used to overwrite the total instead of adding to it.)
		if (amount == 0)
			return true;

		try
		{
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
			std::lock_guard<std::mutex> lock(db_mutex_);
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
	class Transaction
	{
	public:
		explicit Transaction(sqlite3* connection) : connection_(connection) { Execute("BEGIN IMMEDIATE;"); }
		~Transaction()
		{
			if (!sqlite3_get_autocommit(connection_))
				sqlite3_exec(connection_, "ROLLBACK;", nullptr, nullptr, nullptr);
		}
		void Commit() { Execute("COMMIT;"); }

	private:
		void Execute(const char* sql)
		{
			if (sqlite3_exec(connection_, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
				throw std::runtime_error(sqlite3_errmsg(connection_));
		}
		sqlite3* connection_;
	};

	bool Debit(uint64 steam_id, int amount)
	{
		db_ << "UPDATE Players SET Points = Points - ?, TotalSpent = COALESCE(TotalSpent, 0) + ? "
			"WHERE SteamId = ? AND Points >= ?;" << amount << amount << steam_id << amount;
		return sqlite3_changes(db_.connection().get()) == 1;
	}

	std::string BackupPlayers()
	{
		std::string path = db_path_ + ".before-dedupe";
		for (unsigned int suffix = 1; std::filesystem::exists(path); ++suffix)
			path = db_path_ + ".before-dedupe." + std::to_string(suffix);

		// The migration holds the writer lock. A separate read connection sees the stable, committed snapshot,
		// including data in the WAL, and allows the backup API to run before any rows are removed.
		using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
		sqlite3* handle = nullptr;
		const int source_result = sqlite3_open_v2(db_path_.c_str(), &handle, SQLITE_OPEN_READONLY, nullptr);
		Connection source(handle, &sqlite3_close);
		if (source_result != SQLITE_OK)
			throw std::runtime_error("couldn't open the SQLite backup source");

		handle = nullptr;
		const int destination_result = sqlite3_open_v2(path.c_str(), &handle, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
		Connection destination(handle, &sqlite3_close);
		if (destination_result != SQLITE_OK)
			throw std::runtime_error("couldn't create SQLite backup " + path);

		sqlite3_backup* backup = sqlite3_backup_init(destination.get(), "main", source.get(), "main");
		if (!backup)
			throw std::runtime_error(sqlite3_errmsg(destination.get()));
		const int step = sqlite3_backup_step(backup, -1);
		const int finish = sqlite3_backup_finish(backup);
		if (step != SQLITE_DONE || finish != SQLITE_OK)
			throw std::runtime_error("SQLite backup failed: " + std::string(sqlite3_errmsg(destination.get())));
		return path;
	}

	void MigratePlayers()
	{
		Transaction transaction(db_.connection().get());
		int invalid = 0;
		db_ << "SELECT EXISTS(SELECT 1 FROM Players WHERE SteamId IS NULL);" >> invalid;
		if (invalid)
			throw std::runtime_error("ArkShop SQLite migration found a NULL SteamId");

		int duplicates = 0;
		db_ << "SELECT COUNT(*) - COUNT(DISTINCT SteamId) FROM Players;" >> duplicates;
		std::string backup_path;
		if (duplicates > 0)
		{
			backup_path = BackupPlayers();
			int conflicting = 0;
			db_ << "SELECT EXISTS(SELECT 1 FROM Players GROUP BY SteamId HAVING COUNT(*) > 1 AND ("
				"COUNT(DISTINCT COALESCE(hex(CAST(Kits AS BLOB)), 'NULL')) > 1 OR COUNT(DISTINCT quote(Points)) > 1 OR "
				"COUNT(DISTINCT quote(TotalSpent)) > 1));" >> conflicting;
			if (conflicting)
				throw std::runtime_error("Conflicting duplicate ArkShop player records require reconciliation. Backup: " + backup_path);
			db_ << "DELETE FROM Players WHERE Id NOT IN (SELECT MIN(Id) FROM Players GROUP BY SteamId);";
		}

		db_ << "CREATE UNIQUE INDEX IF NOT EXISTS Players_SteamId ON Players (SteamId);";
		int unique_steam_id = 0;
		db_ << "SELECT COUNT(*) FROM pragma_index_list('Players') "
			"WHERE name = 'Players_SteamId' AND [unique] = 1 AND partial = 0 "
			"AND (SELECT COUNT(*) FROM pragma_index_info('Players_SteamId')) = 1 "
			"AND (SELECT name FROM pragma_index_info('Players_SteamId')) = 'SteamId';" >> unique_steam_id;
		if (unique_steam_id != 1)
			throw std::runtime_error("ArkShop requires a unique, single-column SteamId index");
		transaction.Commit();
		if (duplicates > 0)
			Log::GetLog()->warn("Removed {} identical duplicate ArkShop player records. Backup: {}", duplicates, backup_path);
	}

	std::string db_path_;
	std::mutex db_mutex_;
	sqlite::database db_;
};
