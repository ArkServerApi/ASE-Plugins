#pragma once

// The bundled mysql++11 wrapper passes size_t lengths to the C API's unsigned long parameters.
#pragma warning(push)
#pragma warning(disable: 4267)
#include <mysql++11.h>
#pragma warning(pop)

#include <chrono>
#include <limits>
#include <mutex>

#include "IDatabase.h"

class MySql : public IDatabase
{
public:
	explicit MySql(std::string server, std::string username, std::string password, std::string db_name, std::string table_players, const int port)
		: table_players_(move(table_players))
	{
		try
		{
			options_.server = move(server);
			options_.username = move(username);
			options_.password = move(password);
			options_.dbname = move(db_name);
			options_.autoreconnect = true;
			options_.timeout = 30;
			options_.port = port;

			if (db_.open(options_))
			{
				SetupTables();
			}
			else
			{
				Log::GetLog()->critical("Failed to open database connection check your settings! The shop retries every {} seconds.",
					reconnect_interval_seconds);
				next_reconnect_ = std::chrono::steady_clock::now() + std::chrono::seconds(reconnect_interval_seconds);
			}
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
			// IGNORE: the spawn hook calls this for players who already exist, which would log a duplicate key
			// error on every spawn now that failed queries are logged
			return Query(fmt::format("INSERT IGNORE INTO {} (SteamId, Kits) VALUES ({}, '{}')", table_players_, steam_id, "{}"));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool IsPlayerExists(uint64 steam_id) override
	{
		try
		{
			// The bool get_value leaves the value alone and returns false when there is no row; the
			// get_value<int>() form returned an uninitialised int then (also when the query failed)
			int count = 0;
			auto result = Query(fmt::format("SELECT count(1) FROM {} WHERE SteamId = {};", table_players_, steam_id));
			return result && result.get_value(count) && count > 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	std::string GetPlayerKits(uint64 steam_id) override
	{
		std::string kits_config;
		return TryGetPlayerKits(steam_id, kits_config) ? kits_config : "{}";
	}

	bool TryGetPlayerKits(uint64 steam_id, std::string& kits_config) override
	{
		try
		{
			auto result = Query(fmt::format("SELECT Kits FROM {} WHERE SteamId = {};", table_players_, steam_id));
			if (!result || result.is_empty())
				return false;

			// NULL or empty is a player with no kit data yet
			if (!result.get_value(kits_config) || kits_config.empty())
				kits_config = "{}";

			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool UpdatePlayerKits(uint64 steam_id, const std::string& kits_data) override
	{
		try
		{
			// Escaped: a kit name with an apostrophe (Bob's) used to break the statement, so the kit was never saved
			if (!EnsureOpen())
				return false;

			return Query(fmt::format("UPDATE {} SET Kits = '{}' WHERE SteamId = {};", table_players_, Escape(kits_data), steam_id));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool DeleteAllKits() override
	{
		try
		{
			return Query(fmt::format("UPDATE {} SET Kits = '{{}}';", table_players_));
		}
		catch (const std::exception& exception)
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
			auto result = Query(fmt::format("SELECT Points FROM {} WHERE SteamId = {};", table_players_, steam_id));
			if (!result || !result.get_value(points))
				points = 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}

		return points;
	}

	bool SetPoints(uint64 steam_id, int amount) override
	{
		try
		{
			return Query(fmt::format("UPDATE {} SET Points = {} WHERE SteamId = {};", table_players_, amount, steam_id));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	bool AddPoints(uint64 steam_id, int amount) override
	{
		if (amount < 0)
			return false;

		try
		{
			const auto result = Query(fmt::format("UPDATE {} SET Points = Points + {} WHERE SteamId = {} AND Points <= {};",
				table_players_, amount, steam_id, (std::numeric_limits<int>::max)() - amount));
			return result && mysql_affected_rows(db_) == 1;
		}
		catch (const std::exception& exception)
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
			// Only if the balance covers it, in one statement: a purchase or trade on another server using the
			// same database can't spend the same points in between, and the balance can't go negative
			const auto result = Query(fmt::format("UPDATE {} SET Points = Points - {} WHERE SteamId = {} AND Points >= {};",
				table_players_, amount, steam_id, amount));
			if (!result || mysql_affected_rows(db_) != 1)
				return false;

			// Counted only once the points were actually taken
			AddTotalSpent(steam_id, amount);
			return true;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	TransferResult TransferPoints(uint64 sender, uint64 recipient, int amount) override
	{
		if (amount <= 0 || sender == recipient)
			return TransferResult::Failed;

		std::lock_guard<std::mutex> lock(trade_mutex_);
		try
		{
			if (static_cast<MYSQL*>(trade_db_) == nullptr)
			{
				auto options = options_;
				options.autoreconnect = false;
				options.timeout = 5;
				if (!trade_db_.open(options))
					throw std::runtime_error("couldn't open the ArkShop trade connection");
			}

			TradeQuery("START TRANSACTION");
			// Touch the table first to hold its metadata lock while checking the storage engine.
			int points = 0;
			if (!TradeQuery(fmt::format("SELECT Points FROM {} WHERE SteamId = {} FOR UPDATE;", table_players_, sender)).get_value(points)
				|| points < amount)
			{
				TradeQuery("ROLLBACK");
				return TransferResult::InsufficientPoints;
			}

			std::string table(table_players_.size() * 2 + 1, '\0');
			const auto size = mysql_real_escape_string(trade_db_, table.data(), table_players_.c_str(),
				static_cast<unsigned long>(table_players_.size()));
			table.resize(size);
			int transactional = 0;
			if (!TradeQuery(fmt::format(
				"SELECT COUNT(*) FROM information_schema.TABLES t JOIN information_schema.ENGINES e ON e.ENGINE = t.ENGINE "
				"WHERE t.TABLE_SCHEMA = DATABASE() AND t.TABLE_NAME = '{}' AND e.TRANSACTIONS = 'YES';", table))
				.get_value(transactional) || transactional != 1)
			{
				throw std::runtime_error("ArkShop trades require a transactional players table");
			}

			TradeQuery(fmt::format(
				"UPDATE {} SET Points = Points - {}, TotalSpent = COALESCE(TotalSpent, 0) + {} WHERE SteamId = {} AND Points >= {};",
				table_players_, amount, amount, sender, amount));
			if (mysql_affected_rows(trade_db_) != 1)
			{
				TradeQuery("ROLLBACK");
				return TransferResult::Failed;
			}

			TradeQuery(fmt::format("UPDATE {} SET Points = Points + {} WHERE SteamId = {} AND Points <= {};",
				table_players_, amount, recipient, (std::numeric_limits<int>::max)() - amount));
			if (mysql_affected_rows(trade_db_) != 1)
			{
				TradeQuery("ROLLBACK");
				return TransferResult::Failed;
			}
			TradeQuery("COMMIT");
			return TransferResult::Success;
		}
		catch (const std::exception& error)
		{
			trade_db_.close(); // The DB rolls back any incomplete transaction on disconnect.
			Log::GetLog()->error("ArkShop trade database error: {}", error.what());
			return TransferResult::Failed;
		}
	}

	bool AddTotalSpent(uint64 steam_id, int amount) override
	{
		// Negative for a refund; never below 0
		if (amount == 0)
			return true;

		try
		{
			return Query(fmt::format("UPDATE {} SET TotalSpent = GREATEST(TotalSpent + {}, 0) WHERE SteamId = {};", table_players_, amount, steam_id));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

	int GetTotalSpent(uint64 steam_id) override
	{
		int points = 0;

		try
		{
			auto result = Query(fmt::format("SELECT TotalSpent FROM {} WHERE SteamId = {};", table_players_, steam_id));
			if (!result || !result.get_value(points))
				points = 0;
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
		}

		return points;
	}

	bool DeleteAllPoints() override
	{
		try
		{
			return Query(fmt::format("UPDATE {} SET Points = 0;", table_players_));
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Unexpected DB error {}", __FILE__, __FUNCTION__, exception.what());
			return false;
		}
	}

private:
	daotk::mysql::results TradeQuery(const std::string& sql)
	{
		auto result = trade_db_.query(sql);
		if (!result)
			throw std::runtime_error(trade_db_.error_message());
		return result;
	}

	std::mutex trade_mutex_;
	daotk::mysql::connection trade_db_;
	daotk::mysql::connection db_;
	std::string table_players_;

	/**
	 * \brief Runs a query, reconnecting first if the connection was never opened or was dropped. The bundled
	 * wrapper returns empty results on any error without saying why; this logs the reason.
	 */
	/**
	 * \brief True if there is a connection, opening one first if it was never opened (database down at boot).
	 * A dropped connection is reopened by the client library itself (autoreconnect).
	 */
	bool EnsureOpen()
	{
		// Not is_open(): that pings the server, a round trip on every query
		if (static_cast<MYSQL*>(db_) != nullptr)
			return true;

		{
			const auto now = std::chrono::steady_clock::now();
			if (now < next_reconnect_)
				return false;

			// Each try blocks the game thread up to the connect timeout, so try at most every interval and
			// with a short timeout
			next_reconnect_ = now + std::chrono::seconds(reconnect_interval_seconds);
			auto options = options_;
			options.timeout = 5;
			if (!db_.open(options))
			{
				Log::GetLog()->error("({} {}) Database still unreachable; retrying in {} seconds", __FILE__, __FUNCTION__,
					reconnect_interval_seconds);
				return false;
			}

			Log::GetLog()->info("Database connection opened");
		}

		SetupTables();
		return true;
	}

	/**
	 * \brief Runs a query, opening the connection first if needed. The bundled wrapper returns empty results on
	 * any error without saying why, and crashes on a connection that never opened; this logs the reason and
	 * returns empty results instead.
	 */
	daotk::mysql::results Query(const std::string& sql)
	{
		if (!EnsureOpen())
			return {};

		auto result = db_.query(sql);
		if (!result)
		{
			Log::GetLog()->error("({} {}) Query failed ({}): {}", __FILE__, __FUNCTION__, db_.error_code(), db_.error_message());
		}

		return result;
	}

	// Call only with an open connection (EnsureOpen)
	std::string Escape(const std::string& value)
	{
		std::string escaped(value.size() * 2 + 1, '\0');
		const unsigned long length = mysql_real_escape_string(db_, escaped.data(), value.c_str(),
			static_cast<unsigned long>(value.size()));
		escaped.resize(length);
		return escaped;
	}

	static constexpr int reconnect_interval_seconds = 60;

	daotk::mysql::connect_options options_;
	std::chrono::steady_clock::time_point next_reconnect_{};

	void SetupTables()
	{
		const bool result = db_.query(fmt::format("CREATE TABLE IF NOT EXISTS {} ("
			"Id INT NOT NULL AUTO_INCREMENT,"
			"SteamId BIGINT(20) UNSIGNED NOT NULL DEFAULT 0,"
			"Kits LONGTEXT NOT NULL,"
			"Points INT DEFAULT 0,"
			"TotalSpent INT DEFAULT 0,"
			"PRIMARY KEY(Id),"
			"UNIQUE INDEX SteamId_UNIQUE (SteamId ASC)) ENGINE=InnoDB;", table_players_));

		if (!result)
		{
			Log::GetLog()->critical("({} {}) Failed to create table! ({}) {}", __FILE__, __FUNCTION__, db_.error_code(), db_.error_message());
		}

		upgradeDatabase();
	}

	void upgradeDatabase()
	{
		try
		{
			Query(fmt::format("ALTER TABLE `{}` CHANGE COLUMN `Kits` `Kits` LONGTEXT NOT NULL AFTER `SteamId`;", table_players_));
		}
		catch (const std::exception& error)
		{
			Log::GetLog()->critical("({} {}) Failed to update Kits Column: {}", __FILE__, __FUNCTION__, error.what());
		}

		try
		{
			Query(fmt::format("ALTER TABLE `{}` CHANGE COLUMN `SteamId` `SteamId` BIGINT(20) UNSIGNED NOT NULL DEFAULT '0' AFTER `Id`;", table_players_));
		}
		catch (const std::exception& error)
		{
			Log::GetLog()->critical("({} {}) Failed to update SteamId Column: {}", __FILE__, __FUNCTION__, error.what());
		}
	}
};
