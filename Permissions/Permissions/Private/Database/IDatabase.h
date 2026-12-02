#pragma once

#include <cstdint>

#include "../CachedPermission.h"
#ifdef PERMISSIONS_ARK
#include "../Public/ArkPermissions.h"
#else
#include "../Public/AtlasPermissions.h"
#endif

class IDatabase
{
protected:
	std::unordered_map<std::string, std::string> permissionGroups;
	std::unordered_map<uint64, CachedPermission> permissionPlayers;
	std::unordered_map<int, CachedPermission> permissionTribes;
	std::mutex playersMutex, groupsMutex, tribesMutex;

public:
	virtual ~IDatabase() = default;

	virtual bool IsFieldExists(std::string tableName, std::string fieldName) = 0;

	virtual bool IsPlayerExists(uint64 steam_id) = 0;
	virtual bool AddPlayer(uint64 steam_id) = 0;

	virtual bool IsGroupExists(const FString& group) = 0;
	virtual TArray<FString> GetPlayerGroups(uint64 steam_id, bool includeTimed = true) = 0;
	virtual CachedPermission HydratePlayerGroups(uint64 steam_id) = 0;
	virtual TArray<FString> GetGroupPermissions(const FString& group) = 0;
	virtual TArray<FString> GetAllGroups() = 0;
	virtual TArray<uint64> GetGroupMembers(const FString& group) = 0;
	virtual std::optional<std::string> AddPlayerToGroup(uint64 steam_id, const FString& group) = 0;
	virtual std::optional<std::string> RemovePlayerFromGroup(uint64 steam_id, const FString& group) = 0;
	virtual std::optional<std::string> AddGroup(const FString& group) = 0;
	virtual std::optional<std::string> RemoveGroup(const FString& group) = 0;
	virtual std::optional<std::string> GroupGrantPermission(const FString& group, const FString& permission) = 0;
	virtual std::optional<std::string> GroupRevokePermission(const FString& group, const FString& permission) = 0;
	virtual std::optional<std::string> AddPlayerToTimedGroup(uint64 steam_id, const FString& group, int secs, int delaySecs) = 0;
	virtual std::optional<std::string> RemovePlayerFromTimedGroup(uint64 steam_id, const FString& group) = 0;

	virtual bool IsTribeExists(int tribeId) = 0;
	virtual bool AddTribe(int tribeId) = 0;
	virtual TArray<FString> GetTribeGroups(int tribeId, bool includeTimed = true) = 0;
	virtual CachedPermission HydrateTribeGroups(int tribeId) = 0;
	virtual std::optional<std::string> AddTribeToGroup(int tribeId, const FString& group) = 0;
	virtual std::optional<std::string> RemoveTribeFromGroup(int tribeId, const FString& group) = 0;
	virtual std::optional<std::string> AddTribeToTimedGroup(int tribeId, const FString& group, int secs, int delaySecs) = 0;
	virtual std::optional<std::string> RemoveTribeFromTimedGroup(int tribeId, const FString& group) = 0;

	// False means a local write overlapped the snapshot and the caller should retry.
	virtual bool Init() = 0;
	// Each returns nullopt if the read failed, so a failed sync keeps the current cache instead of emptying it.
	virtual std::optional<std::unordered_map<std::string, std::string>> InitGroups() = 0;
	virtual std::optional<std::unordered_map<uint64, CachedPermission>> InitPlayers() = 0;
	virtual std::optional<std::unordered_map<int, CachedPermission>> InitTribes() = 0;

	// Permission-callback cache. Shared by both backends; entries are dropped on the next sync.
	bool GetCachedPlayerCallbackGroups(uint64 steam_id, const FString& callbackName, TArray<FString>& out)
	{
		std::lock_guard<std::mutex> lg(playersMutex);
		return FindCallbackGroups(permissionPlayers, steam_id, callbackName, out);
	}

	bool GetCachedTribeCallbackGroups(int tribeId, const FString& callbackName, TArray<FString>& out)
	{
		std::lock_guard<std::mutex> lg(tribesMutex);
		return FindCallbackGroups(permissionTribes, tribeId, callbackName, out);
	}

	void UpdatePlayerGroupCallbacks(uint64 steam_id, const FString& callbackName, const TArray<FString>& groups)
	{
		std::lock_guard<std::mutex> lg(playersMutex);
		if (auto it = permissionPlayers.find(steam_id); it != permissionPlayers.end())
			it->second.CallbackGroups[callbackName.ToString()] = groups;
	}

	void UpdateTribeGroupCallbacks(int tribeId, const FString& callbackName, const TArray<FString>& groups)
	{
		std::lock_guard<std::mutex> lg(tribesMutex);
		if (auto it = permissionTribes.find(tribeId); it != permissionTribes.end())
			it->second.CallbackGroups[callbackName.ToString()] = groups;
	}

protected:
	// Mark the entire local write, including SQL and the cache update. Compound writes can nest.
	class LocalWrite
	{
	public:
		explicit LocalWrite(IDatabase& database) : database_(database)
		{
			std::lock_guard lock(database_.syncStateMutex_);
			++database_.activeWrites_;
			++database_.writeGeneration_;
		}

		~LocalWrite()
		{
			std::lock_guard lock(database_.syncStateMutex_);
			--database_.activeWrites_;
		}

		LocalWrite(const LocalWrite&) = delete;
		LocalWrite& operator=(const LocalWrite&) = delete;

	private:
		IDatabase& database_;
	};

	// Group names are stored inside comma-separated lists and "delay;expire;name" timed entries,
	// so a ',' or ';' in a name would corrupt every row that references it.
	static std::optional<std::string> ValidateGroupName(const FString& group)
	{
		if (group.IsEmpty())
			return "Group name can't be empty";
		const std::string name = group.ToString();
		if (name.find_first_of(",;") != std::string::npos)
			return "Group name can't contain ',' or ';'";
		return {};
	}

	bool ReadAndApplySync()
	{
		std::uint64_t generation;
		{
			std::lock_guard lock(syncStateMutex_);
			if (activeWrites_ != 0)
				return false;
			generation = writeGeneration_;
		}

		auto groups = InitGroups();
		auto players = InitPlayers();
		auto tribes = InitTribes();

		// Publish under the generation lock so a local write cannot start between the check and swap.
		std::scoped_lock lock(syncStateMutex_, groupsMutex, playersMutex, tribesMutex);
		if (generation != writeGeneration_)
			return false;

		if (groups)
			permissionGroups.swap(*groups);
		if (players)
			permissionPlayers.swap(*players);
		if (tribes)
			permissionTribes.swap(*tribes);
		return true;
	}

private:
	std::mutex syncStateMutex_;
	std::uint64_t writeGeneration_ = 0;
	unsigned int activeWrites_ = 0;

	template <typename Map, typename Key>
	static bool FindCallbackGroups(Map& map, const Key& key, const FString& callbackName, TArray<FString>& out)
	{
		auto it = map.find(key);
		if (it == map.end())
			return false;
		auto cached = it->second.CallbackGroups.find(callbackName.ToString());
		if (cached == it->second.CallbackGroups.end())
			return false;
		out = cached->second;
		return true;
	}
};
