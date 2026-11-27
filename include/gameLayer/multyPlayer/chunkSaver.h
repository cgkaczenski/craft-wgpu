#pragma once
#include <chunk.h>
#include <fstream>
#include <string>
#include <gameplay/weather.h>
#include <map>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

struct SavedChunk;
struct EntityData;
struct PlayerInventory;

struct WorldSaver
{
	std::string savePath = "";

	//returns false if chunk hasn't been saved
	bool loadChunk(ChunkData &c);
	void saveChunk(ChunkData &c);
	void saveChunkBlockData(SavedChunk &c);

	void loadEntityData(EntityData &entityData, glm::ivec2 chunkPosition);

	void loadBlockData(SavedChunk &c);


	void saveEntitiesForChunk(SavedChunk &c);
	void appendEntitiesForChunk(glm::ivec2 chunkPos);


	void saveChunkDataInFile(std::fstream &f, ChunkData &c, int index);
	void appendChunkDataInFile(std::fstream &f, ChunkData &c);
	void loadChunkAtIndex(std::fstream &f, ChunkData &c, int index);
	void loadChunkAtIndex(std::istream &f, ChunkData &c, int index);

	void saveEntityId(std::uint64_t eid);

	bool loadEntityId(std::uint64_t &eid);

	// Milestone G1: the world clock and the weather, in clock.bin.
	void saveWorldClock(const WorldClock &clock);
	bool loadWorldClock(WorldClock &clock);

	// The last spot a player was in (2026-11-26): their feet and where they
	// looked (the Player's bodyOrientation and lookDirectionAnimation), in
	// lastSpot.txt. A world joined again starts there instead of the spawn.
	struct LastSpot
	{
		glm::dvec3 position = {};
		glm::vec2 bodyOrientation = {0, -1};
		glm::vec3 lookDirectionAnimation = {0, 0, -1};
	};
	void saveLastSpot(const LastSpot &spot);
	bool loadLastSpot(LastSpot &spot);

	// The player's inventory and selected hotbar slot (2026-11-26), in
	// inventory.bin next to lastSpot.txt. A world joined again gives them
	// back; a world with no save gives the starting kit.
	void savePlayerInventory(PlayerInventory &inventory, int hotbarSlot);
	bool loadPlayerInventory(PlayerInventory &inventory, int &hotbarSlot);

	// Named places for /tp <name> (2026-11-26), in places.txt: a line
	// "name x y z" each, feet position. The file can be edited by hand.
	std::map<std::string, glm::dvec3> places;
	void savePlaces();
	void loadPlaces();

	glm::ivec3 spawnPosition = glm::ivec3(0, 107, 0); //todo probably move from here

};