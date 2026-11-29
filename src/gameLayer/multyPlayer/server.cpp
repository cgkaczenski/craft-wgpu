#include "multyPlayer/server.h"
#include <glm/vec3.hpp>
#include "chunkSystem.h"
#include "threadStuff.h"
#include <thread>
#include <mutex>
#include <queue>
#include "worldGenerator.h"
#include <unordered_map>
#include <iostream>
#include <atomic>
#include <enet/enet.h>
#include "multyPlayer/packet.h"
#include "multyPlayer/enetServerFunction.h"
#include <platformTools.h>
#include <fstream>
#include <sstream>
#include <structure.h>
#include <biome.h>
#include <unordered_set>
#include <profilerLib.h>
#include "multyPlayer/chunkSaver.h"
#include "multyPlayer/serverChunkStorer.h"
#include <multyPlayer/tick.h>
#include <multyPlayer/splitUpdatesLogic.h>
#include <gameplay/crafting.h>
#include <gameplay/cat.h>
#include <gameplay/gameplayRules.h>
#include <gameplay/food.h>
#include <profiler.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <magic_enum.hpp>

static std::atomic<bool> serverRunning = false;

bool serverStartupStuff(const std::string &path);

bool isServerRunning()
{
	return serverRunning;
}

static std::string hostedWorldPath;
const std::string &getHostedWorldPath() { return hostedWorldPath; }

bool startServer(const std::string &path)
{

	bool expected = 0;
	if (serverRunning.compare_exchange_strong(expected, 1))
	{
		if (!serverStartupStuff(path))
		{
			serverRunning = false;
			return 0;
		}

		hostedWorldPath = path;
		return 1;
	}
	else
	{
		return 0;
	}
}


void updateLoadedChunks(
	WorldGenerator &wg,
	StructuresManager &structureManager,
	BiomesManager &biomesManager,
	std::vector<SendBlocksBack> &sendNewBlocksToPlayers,
	WorldSaver &worldSaver, bool generateNewChunks, std::minstd_rand &rng);


struct ServerData
{

	//todo probably move this just locally
	ServerChunkStorer chunkCache = {};
	ENetHost *server = nullptr;
	ServerSettings settings = {};

	float tickTimer = 0;
	float tickDeltaTime = 0;
	int tickDeltaTimeMs = 0;
	int ticksPerSeccond = 0;
	int runsPerSeccond = 0;
	float seccondsTimer = 0;

	float saveEntitiesTimer = 5;
	std::uint64_t lastTimer = 0;

	//this is used as an unique id for chunk packets
	unsigned int chunkPacketId = 0;

}sd;

int outTicksPerSeccond = 0;

int getServerTicksPerSeccond()
{
	return outTicksPerSeccond;
}

ServerChunkStorer &getServerChunkStorer()
{
	return sd.chunkCache;
}

void clearSD(WorldSaver &worldSaver)
{
	//todo saveEntityId stuff
	//worldSaver.saveEntityId(getCurrentEntityId());
	sd.chunkCache.saveAllChunks(worldSaver);
	sd.chunkCache.cleanup();
	closeThreadPool();
}

int getChunkCapacity()
{
	return sd.chunkCache.savedChunks.size();
}

void closeServer()
{
	//todo cleanup stuff
	if (serverRunning)
	{
		hostedWorldPath.clear();

		closeEnetListener();
		printChunkGenerationStats();


		//close loop
		serverRunning = false;

		//then signal the barier from the task waiting to unlock the mutex

		//then wait for the server to close
		//serverThread.join();

		enet_host_destroy(sd.server);

		//todo clear othher stuff
		sd = {};
	}

	//serverSettingsMutex.unlock();
}


//Note: it is a problem that the block validation and the item validation are on sepparate threads.
bool computeRevisionStuff(Client &client, bool allowed, 
	const EventId &eventId, std::uint64_t *oldid, std::uint64_t *newid)
{

	permaAssertComment((oldid == 0 && newid == 0) || (oldid != 0 && newid != 0),
		"both ids should be supplied or none");


	bool noNeedToNotifyUndo = false;

	if (client.revisionNumber > eventId.revision)
	{
		//if the revision number is increased it means that we already undoed all those moves
		allowed = false;
		noNeedToNotifyUndo = true;
		//std::cout << "Server revision number ignore: " << client->revisionNumber << " "
		//	<< i.t.eventId.revision << "\n";
	}


	//validate event
	if(allowed)
	{
		if (oldid && newid)
		{
			Packet packet;
			packet.header = headerValidateEventAndChangeID;

			Packet_ValidateEventAndChangeId packetData;
			packetData.eventId = eventId;
			packetData.oldId = *oldid;
			packetData.newId = *newid;

			sendPacket(client.peer, packet,
				(char *)&packetData, sizeof(Packet_ValidateEventAndChangeId),
				true, channelChunksAndBlocks);
		}
		else
		{
			Packet packet;
			packet.header = headerValidateEvent;

			Packet_ValidateEvent packetData;
			packetData.eventId = eventId;

			sendPacket(client.peer, packet,
				(char *)&packetData, sizeof(Packet_ValidateEvent),
				true, channelChunksAndBlocks);
		}
		
	}
	else if (!noNeedToNotifyUndo)
	{
		Packet packet;
		//packet.cid = i.cid;
		packet.header = headerInValidateEvent;

		Packet_InValidateEvent packetData;
		packetData.eventId = eventId;

		client.revisionNumber++;

		sendPacket(client.peer, packet, (char *)&packetData,
			sizeof(Packet_ValidateEvent), true, channelChunksAndBlocks);
	}

	return allowed;
}

bool serverStartupStuff(const std::string &path)
{
	//reset data
	sd = ServerData{};


	//start enet server
	ENetAddress adress;
	adress.host = ENET_HOST_ANY;
	adress.port = 7771;
	ENetEvent event;

	//first param adress, players limit, channels, bandwith limit
	sd.server = enet_host_create(&adress, 32, SERVER_CHANNELS, 0, 0);


	if (!sd.server)
	{
		//todo some king of error reporting to the player
		return 0;
	}

	if (!startEnetListener(sd.server, path))
	{
		enet_host_destroy(sd.server);
		sd.server = 0;
		return 0;
	}

	sd.lastTimer = getTimer();

	return true;
}


void updateOtherPlayerSettings(Client &client)
{
	Packet_UpdateOwnOtherPlayerSettings packet;
	packet.otherPlayerSettings = client.playerData.otherPlayerSettings;

	sendPacket(client.peer, headerUpdateOwnOtherPlayerSettings,
		&packet, sizeof(packet), true, channelChunksAndBlocks);
}

void changePlayerGameMode(std::uint64_t cid, unsigned char gameMode)
{

	auto client = getClientNotLocked(cid);

	if (client)
	{
		if (client->playerData.otherPlayerSettings.gameMode != gameMode)
		{
			client->playerData.otherPlayerSettings.gameMode = gameMode;

			updateOtherPlayerSettings(*client);
		}

	}
}


ServerSettings getServerSettingsCopy()
{
	return sd.settings;
}

ServerSettings &getServerSettingsReff()
{
	return sd.settings;
}

unsigned int getRandomTickSpeed()
{
	return sd.settings.randomTickSpeed;
}

void setServerSettings(ServerSettings settings)
{
	for (auto &s : sd.settings.perClientSettings)
	{
		auto it = settings.perClientSettings.find(s.first);
		if (it != settings.perClientSettings.end())
		{
			s.second = it->second;
		}
	}
}

void genericBroadcastEntityDeleteFromServerToPlayer(std::uint64_t eid, bool reliable, 
	std::unordered_map<std::uint64_t, Client *> &allClients, 
	glm::ivec2 lastChunkClientsGotUpdates)
{
	Packet packet;
	packet.header = headerRemoveEntity;

	Packet_RemoveEntity data;
	data.EID = eid;

	broadCast(packet, &data, sizeof(data),
		nullptr, reliable, channelEntityPositions);
}


void genericBroadcastEntityKillFromServerToPlayer(std::uint64_t eid, bool reliable, ENetPeer *peerToIgnore)
{
	Packet packet;
	packet.header = headerKillEntity;

	Packet_KillEntity data;
	data.EID = eid;

	broadCast(packet, &data, sizeof(data),
		peerToIgnore, reliable, channelEntityPositions);
}

// The spawn's height: from worldSaver.spawnPosition, down through air to the
// ground, then up to the first free spot with something solid under it. Only
// while the spawn chunk is loaded; otherwise spawnPosition stays as it is.
static void correctSpawnHeight(WorldSaver &worldSaver)
{
	glm::ivec3 spawnPos = worldSaver.spawnPosition;
	auto spawnChunk = sd.chunkCache.getChunkOrGetNull(divideChunk(spawnPos.x),
		divideChunk(spawnPos.z));

	//only if the chunk is loaded for now
	if (spawnChunk)
	{
		glm::ivec3 blockPos = spawnPos;
		blockPos.x = modBlockToChunk(blockPos.x);
		blockPos.z = modBlockToChunk(blockPos.z);

		if (blockPos.y >= CHUNK_HEIGHT)
		{
			worldSaver.spawnPosition.y = CHUNK_HEIGHT;
		}
		else
		{
			if (blockPos.y < 1)
			{
				blockPos.y = 1;
			}

			//try down first
			{
				while (true)
				{
					auto b = spawnChunk->chunk.safeGet(blockPos.x, blockPos.y, blockPos.z);

					if (!b)
					{
						break;
					}

					if (!b->isColidable())
					{
						auto bunder = spawnChunk->chunk.safeGet(blockPos.x, blockPos.y - 1, blockPos.z);
						if (bunder && !bunder->isColidable())
						{
							blockPos.y--;
						}
						else
						{
							break;
						}
					}
					else
					{
						break;
					}
				}
			}
			
			while (true)
			{
				auto b = spawnChunk->chunk.safeGet(blockPos.x, blockPos.y, blockPos.z);

				if (!b)
				{
					worldSaver.spawnPosition.y = blockPos.y;
					break;
				}

				if (!b->isColidable())
				{
					auto bunder = spawnChunk->chunk.safeGet(blockPos.x, blockPos.y - 1, blockPos.z);
					if (bunder && bunder->isColidable())
					{
						auto bUp = spawnChunk->chunk.safeGet(blockPos.x, blockPos.y + 1, blockPos.z);
						if (!bUp || !bUp->isColidable())
						{
							//good
							worldSaver.spawnPosition.y = blockPos.y;
							break;
						}
					}
				}
				blockPos.y++;
			}

		}
	}
}

// Loads (or generates) the spawn chunk and places the spawn on its ground,
// before any player can join. Without it, the first player of a run got
// whatever spawnPosition held when it connected: the default height, or the
// corrected one if a tick had already found the chunk loaded.
void loadSpawnChunkAndPlaceSpawn(WorldGenerator &wg, StructuresManager &structuresManager,
	BiomesManager &biomesManager, WorldSaver &worldSaver)
{
	// The spawn chunk and its neighbours, two chunks each way: generating a
	// chunk writes its trees and other structures into the neighbours that
	// are loaded, so the spawn's ground is only final once every chunk whose
	// structures can reach it exists. The joining player needs them anyway.
	// No player can have been sent anything yet, so the blocks this would
	// send back to players are dropped.
	std::vector<SendBlocksBack> sendNewBlocksToPlayers;
	// OURCRAFT_SPAWN="x,y,z" moves the spawn, for scripted screenshots: with
	// y under the ground, the player comes up in the first cave above it.
	if (const char *env = std::getenv("OURCRAFT_SPAWN"))
	{
		glm::ivec3 p = worldSaver.spawnPosition;
		if (std::sscanf(env, "%d,%d,%d", &p.x, &p.y, &p.z) == 3) { worldSaver.spawnPosition = p; }
	}
	const glm::ivec3 spawnPos = worldSaver.spawnPosition;
	const int spawnChunkX = divideChunk(spawnPos.x);
	const int spawnChunkZ = divideChunk(spawnPos.z);
	constexpr int radius = 2;
	for (int z = -radius; z <= radius; z++)
	{
		for (int x = -radius; x <= radius; x++)
		{
			sd.chunkCache.getOrCreateChunk(spawnChunkX + x, spawnChunkZ + z,
				wg, structuresManager, biomesManager, sendNewBlocksToPlayers, worldSaver);
		}
	}
	correctSpawnHeight(worldSaver);
	std::cout << "Spawn: " << worldSaver.spawnPosition.x << ", " << worldSaver.spawnPosition.y << ", "
		<< worldSaver.spawnPosition.z << "\n";
}

void serverWorkerUpdate(
	WorldGenerator &wg,
	StructuresManager &structuresManager,
	BiomesManager &biomesManager,
	WorldSaver &worldSaver,
	std::vector<ServerTask> &serverTask,
	float deltaTime, Profiler &serverProfiler
	)
{

#pragma region timers stuff
	auto currentTimer = getTimer();
	sd.tickTimer += deltaTime;
	sd.seccondsTimer += deltaTime;
	sd.tickDeltaTime += deltaTime;
	sd.saveEntitiesTimer -= deltaTime;
	auto deltaTimeMS = currentTimer - sd.lastTimer;
	sd.tickDeltaTimeMs += deltaTimeMS;
#pragma endregion

	auto &settings = sd.settings;

	static std::minstd_rand rng(std::random_device{}());


#pragma region send chunks to players

	serverProfiler.startSubProfile("Send Chunks To players");

	std::vector<SendBlocksBack> sendNewBlocksToPlayers;
	bool generateNewChunks = true;
	if (sd.seccondsTimer * targetTicksPerSeccond >= sd.runsPerSeccond)
	{
		generateNewChunks = false; // the server can potentially lag a little, so we stop sending chunks
	}

	if (sd.ticksPerSeccond < 5)
	{
		//make sure we still generate at least a few chunks even though the server is lagging
		generateNewChunks = true;
	}

	updateLoadedChunks(wg, structuresManager, biomesManager, sendNewBlocksToPlayers,
		worldSaver, generateNewChunks, rng);

	serverProfiler.endSubProfile("Send Chunks To players");


#pragma endregion


#pragma region unload chunks
	serverProfiler.startSubProfile("Unload chunks");
	sd.chunkCache.unloadChunksThatNeedUnloading(worldSaver, 2);
	serverProfiler.startSubProfile("Unload chunks");
#pragma endregion



	//here used to be the tasks


	//todo check if there are too many loaded chunks and unload them before processing
	//generate chunk

#pragma region gameplay tick


	if (sd.tickTimer > 1.f / targetTicksPerSeccond)
	{

	#pragma region set players in their chunks
		for (auto &c : sd.chunkCache.savedChunks)
		{
			c.second->entityData.players.clear();
		}

		//todo move in tick probably
		//set players in their chunks, set players in chunks

		for (auto &client : getAllClientsReff())
		{

			auto cPos = determineChunkThatIsEntityIn(client.second.playerData.entity.position);

			auto chunk = sd.chunkCache.getChunkOrGetNull(cPos.x, cPos.y);

			permaAssertComment(chunk, "Error, A chunk that a player is in unloaded...");

			chunk->entityData.players[client.first] = &client.second.playerData;
			sd.chunkCache.entityChunkPositions[client.first] = cPos;

		}

	#pragma endregion


		//ALL CHUNKS THAT PLAYERS ARE IN SHOULD BE LOADED!!!!


		//for (auto &c : sd.chunkCache.savedChunks)
		//{
		//	c.second->entityData.players.clear();
		//}
		//
		//for (auto &client : getAllClients())
		//{
		//
		//	auto cPos = determineChunkThatIsEntityIn(client.second.playerData.entity.position);
		//	
		//	auto chunk = sd.chunkCache.getChunkOrGetNull(cPos.x, cPos.y);
		//
		//	permaAssertComment(chunk, "Error, A chunk that a player is in unloaded...");
		//
		//	chunk->entityData.players.insert({client.first, &client.second.playerData});
		//
		//}

		//todo if first time ever or not do it if the chunk isn't loaded!
	#pragma region replace spawn position
		//TODO this should also run when someone wants to respawn.
		// loadSpawnChunkAndPlaceSpawn already ran it once at startup.
		correctSpawnHeight(worldSaver);
	#pragma endregion


		sd.tickTimer -= (1.f / targetTicksPerSeccond);
		sd.tickTimer = std::min(sd.tickTimer, 2.f / targetTicksPerSeccond);

		sd.ticksPerSeccond++;

		if(settings.perClientSettings.size())
		{


			if (settings.perClientSettings.begin()->second.resendInventory)
			{
				settings.perClientSettings.begin()->second.resendInventory = false;
				auto &c = getAllClientsReff();

				sendPlayerInventoryAndIncrementRevision(c.begin()->second);
			}

			if (settings.perClientSettings.begin()->second.damage)
			{
				settings.perClientSettings.begin()->second.damage = false;
				auto &c = getAllClientsReff();

				c.begin()->second.playerData.applyDamageOrLife(-10);
			}

			if (settings.perClientSettings.begin()->second.heal)
			{
				settings.perClientSettings.begin()->second.heal = false;
				auto &c = getAllClientsReff();

				c.begin()->second.playerData.applyDamageOrLife(10);
			}

			if (settings.perClientSettings.begin()->second.generateStructure)
			{
				settings.perClientSettings.begin()->second.generateStructure = false;
				auto &c = getAllClientsReff();

				glm::ivec3 pos = c.begin()->second.playerData.getPosition();
				pos.y -= 21;
					
				StructureToGenerate s;
				s.type = Structure_MinesDungeon;
				s.randomNumber1 = getRandomNumberFloat(rng, 0, 1);
				s.randomNumber2 = getRandomNumberFloat(rng, 0, 1);
				s.randomNumber3 = getRandomNumberFloat(rng, 0, 1);
				s.randomNumber4 = getRandomNumberFloat(rng, 0, 1);
				s.pos = pos;
				s.replaceBlocks = true;

				std::unordered_map<glm::ivec2, SavedChunk *, Ivec2Hash> newCreatedOrLoadedChunks;
				std::vector<glm::ivec3> controlBlocks;
				sd.chunkCache.generateStructure(s, structuresManager, newCreatedOrLoadedChunks,
					sendNewBlocksToPlayers, &controlBlocks);

			}


			//TODO chunks shouldn't be nullptrs so why check them?
			//	// so maybe just perma assert comment at the beginning

			//if (settings.perClientSettings.begin()->second.killApig)
			//{
			//	settings.perClientSettings.begin()->second.killApig = false;
			//
			//	
			//
			//	for (auto &c : sd.chunkCache.savedChunks)
			//	{
			//		if (c.second && c.second->entityData.pigs.size())
			//		{
			//			killEntity(worldSaver, c.second->entityData.pigs.begin()->first);
			//			break;
			//		}
			//	}
			//
			//}
		}



		//todo error and warning logs for server.


		//todo get all clients should probably dissapear.
		auto &clients = getAllClientsReff();

		for (auto &c : clients)
		{
			c.second.playerData.inventory.sanitize();
		}

		splitUpdatesLogic(sd.tickDeltaTime, sd.tickDeltaTimeMs,
			currentTimer, sd.chunkCache, rng(), clients, worldSaver, serverTask,
			serverProfiler);

		sd.tickDeltaTime = 0;
		sd.tickDeltaTimeMs = 0;
	}

	//std::cout << deltaTime << " <- dt / 1/dt-> " << (1.f / (deltaTime)) << "\n";

	//std::cout << seccondsTimer << '\n';

	sd.runsPerSeccond++;

	if (sd.seccondsTimer >= 1)
	{
		sd.seccondsTimer -= 1;
		sd.seccondsTimer = std::min(sd.seccondsTimer, 1.f);
		//std::cout << "Server ticks per seccond: " << sd.ticksPerSeccond << "\n";
		//std::cout << "Server runs per seccond: " << sd.runsPerSeccond << "\n";
		outTicksPerSeccond = sd.ticksPerSeccond;
		sd.ticksPerSeccond = 0;
		sd.runsPerSeccond = 0;
	}

#pragma endregion

	//this are blocks created by new chunks so everyone needs them
	if (!sendNewBlocksToPlayers.empty())
	{
		Packet_PlaceBlocks *newBlocks = new Packet_PlaceBlocks[sendNewBlocksToPlayers.size()];

		Packet packet;
		packet.cid = 0;
		packet.header = headerPlaceBlocks;

		int i = 0;
		for (auto &b : sendNewBlocksToPlayers)
		{
			//todo an option to send multiple blocks per place block
			//std::cout << "Sending block...";

			//Packet packet;
			//packet.cid = 0;
			//packet.header = headerPlaceBlock;
			//
			//Packet_PlaceBlock packetData;
			//packetData.blockPos = b.pos;
			//packetData.blockType = b.block;
			//
			//broadCast(packet, &packetData, sizeof(Packet_PlaceBlock), nullptr, true, channelChunksAndBlocks);

			newBlocks[i].blockPos = b.pos;
			newBlocks[i].blockInfo = b.blockInfo;

			i++;
		}

		broadCast(packet, newBlocks,
			sizeof(Packet_PlaceBlocks) * sendNewBlocksToPlayers.size(),
			nullptr, true, channelChunksAndBlocks);


		delete[] newBlocks;
	}

#pragma region save stuff
	//save one chunk on disk
	serverProfiler.startSubProfile("Save chunk on disk");
	sd.chunkCache.saveNextChunk(worldSaver);
	serverProfiler.endSubProfile("Save chunk on disk");

	//mark all entities as dirty every 5 secconds, so we save them
	//TODO some chunks aren't in the simulation distance so ther's no need to mark them as dirty.
	//so find a way to check if a chunk was inactive since the last update.
	if (sd.saveEntitiesTimer <= 0)
	{
		sd.saveEntitiesTimer = 5;

		for (auto &c : sd.chunkCache.savedChunks)
		{
			c.second->otherData.dirtyEntity = true;
		}

	}
#pragma endregion

	sd.lastTimer = currentTimer;

}



std::uint64_t getTimer()
{
	static const auto start_time = std::chrono::steady_clock::now();
	auto now = std::chrono::steady_clock::now();
	auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time).count();
	return millis;
}


void addCidToServerSettings(std::uint64_t cid)
{
	sd.settings.perClientSettings.insert({cid, {}});
}

void removeCidFromServerSettings(std::uint64_t cid)
{
	sd.settings.perClientSettings.erase(cid);
}


void onPacketDestroyForChunkSending(ENetPacket *packet)
{
	unsigned int userData = (unsigned int)(uintptr_t)packet->userData;
	
	Packet p = {};
	size_t dataSize = 0;
	parsePacket(*packet, p, dataSize);

	auto cid = p.cid;


	auto &clients = getAllClientsReff();

	auto found = clients.find(cid);
	if (found != clients.end())
	{
		auto rez = found->second.chunksPacketPendingConfirmation.erase(userData);
		int a = 0;
	}

	// Custom logic for when the packet is destroyed
	//std::cout << "Packet of size " << packet->dataLength << " was destroyed (acknowledged or dropped)." << std::endl;
}


//adds loaded chunks.
void updateLoadedChunks(
	WorldGenerator &wg,
	StructuresManager &structureManager,
	BiomesManager &biomesManager,
	std::vector<SendBlocksBack> &sendNewBlocksToPlayers,
	WorldSaver &worldSaver, bool generateNewChunks, std::minstd_rand &rng)
{


	constexpr const int MAX_GENERATE = 1;
	constexpr const int MAX_LOAD = 5;
	constexpr const int MAX_CHUNKS_PENDING = 5; //how many packets can be waiting to be sent at one time

	for (auto &c : sd.chunkCache.savedChunks)
	{
		c.second->otherData.shouldUnload = true;
		c.second->otherData.withinSimulationDistance = false;
	}

	auto &clients = getAllClientsReff();


	//todo a better way to prioritize ordering and stuff
	std::vector<glm::ivec2> positions;
	positions.reserve(200);

	std::vector<uint64_t> cids;
	cids.reserve(clients.size());

	for (auto &cl : clients)
	{
		cids.push_back(cl.first);
	}

	std::shuffle(cids.begin(), cids.end(), rng);


	int geenratedThisFrame = 0;
	int loadedThisFrame = 0;
	for (auto cid : cids)
	{

		auto &client = clients[cid];
		//if (c.second.playerData.killed) { continue; }


		glm::ivec2 pos(divideChunk(client.playerData.entity.position.x),
			divideChunk(client.playerData.entity.position.z));
		
		auto playerBlockPos = from3DPointToBlock(client.playerData.entity.position);

		int distance = (client.playerData.entity.chunkDistance/2) + 1;

		auto clientCid = cid;

		//drop chunks that are too far
		{
			for (auto it = client.loadedChunks.begin(); it != client.loadedChunks.end();)
			{

				if (!isChunkInRadius({playerBlockPos.x, playerBlockPos.z}, *it, client.playerData.entity.chunkDistance))
				{
					it = client.loadedChunks.erase(it);
				}
				else
				{
					++it;
				}
			}
		}
		positions.clear();

		for (int i = -distance; i <= distance; i++)
			for (int j = -distance; j <= distance; j++)
			{
				glm::vec2 vect(i, j);
				auto chunkPos = pos + glm::ivec2(i, j);

				if (isChunkInRadius({playerBlockPos.x, playerBlockPos.z}, 
					chunkPos, client.playerData.entity.chunkDistance))
				{
					//if (client.loadedChunks.find(chunkPos) ==
					//	client.loadedChunks.end())
					{
						positions.push_back({chunkPos});
					}
				}
			}
		
		//make sure we send the right chunks if the player is right at the border corner between 4 chunks
		auto posAugmentedForSort = glm::ivec2(divideChunk(playerBlockPos.x-1), divideChunk(playerBlockPos.z-1));
		std::sort(positions.begin(), positions.end(),
			[&](auto &a, auto &b)
		{
			glm::vec2 diff1 = a - posAugmentedForSort;
			float distance1 = glm::dot(diff1, diff1);

			glm::vec2 diff2 = b - posAugmentedForSort;
			float distance2 = glm::dot(diff2, diff2);

			return distance1 < distance2;
		});

		bool generatedChunkPlayerIsIn = 0;
		for (auto chunkPos : positions)
		{
			SavedChunk *c = 0;

			bool generateMoreChunks = true;
			if (geenratedThisFrame >= MAX_GENERATE)generateMoreChunks = false;
			if (loadedThisFrame >= MAX_LOAD)generateMoreChunks = false;

			bool canSendMoreChunks = true;


			if ((generateNewChunks && (generateMoreChunks))
				
				//always generate the chunk that the player is in
				|| (chunkPos == pos))
			{

				if (chunkPos == pos) { generatedChunkPlayerIsIn = true; }

				bool generated = 0;
				bool loaded = 0;

				//generate new chunks! (or load them)
				c = sd.chunkCache.getOrCreateChunk(chunkPos.x, chunkPos.y,
					wg, structureManager, biomesManager, sendNewBlocksToPlayers, 
					worldSaver, &generated, &loaded
				);

				if (generated)
				{
					geenratedThisFrame++;
				}
				
				if(loaded)
				{
					loadedThisFrame++;
				}
			}
		

			//number of chunks that are being sent rn
			//stop sending more chunks than the pending number
			int currentPendingChunks = client.chunksPacketPendingConfirmation.size();
			if (currentPendingChunks > MAX_CHUNKS_PENDING) { canSendMoreChunks = false; }


			//always generate the chunk player is in,
			{

				if (!c)
				{
					c = sd.chunkCache.getChunkOrGetNull(chunkPos.x, chunkPos.y);
				}

				if (c)
				{
					c->otherData.shouldUnload = false;

					if (isChunkInRadius({playerBlockPos.x, playerBlockPos.z},
						chunkPos, getServerSettingsReff().simulationDistanceRadius*2))
					{
						c->otherData.withinSimulationDistance = true;
					}


					//send chunk to player
				#pragma region send chunk to player

					if (client.loadedChunks.find(chunkPos) ==
						client.loadedChunks.end() && (canSendMoreChunks || chunkPos == pos))
					{

						client.loadedChunks.insert(chunkPos);

						Packet packet;
						packet.header = headerRecieveChunk;
						packet.cid = clientCid;

						//if you have modified Packet_RecieveChunk make sure you didn't break this!
						static_assert(sizeof(Packet_RecieveChunk) == sizeof(ChunkData));

						{
							//TODO merge this 2 packets into one!

							client.chunksPacketPendingConfirmation.insert(sd.chunkPacketId);

							sendPacketAndCompress(client.peer, packet, (char *)(&c->chunk),
								sizeof(Packet_RecieveChunk), true, channelChunksAndBlocks,
								onPacketDestroyForChunkSending, sd.chunkPacketId++);


							std::vector<unsigned char> blockData;
							c->blockData.formatBlockData(blockData, c->chunk.x, c->chunk.z);

							if (blockData.size())
							{
								Packet packet;
								packet.header = headerRecieveEntireBlockDataForChunk;

								if (blockData.size() > 100)
								{
									sendPacketAndCompress(client.peer, packet, (char *)blockData.data(),
										blockData.size(), true, channelChunksAndBlocks);
								}
								else
								{
									sendPacket(client.peer, packet, (char *)blockData.data(),
										blockData.size(), true, channelChunksAndBlocks);
								};

							}

						}
					}
				#pragma endregion




				}

			};

			

		};


	}


};
	


enum TokenType : int
{
	None,
	Identifier,
	Number,
	Symbol
};

struct TokenCommand
{
	int type = 0;
	std::string value = "";
	double number = 0;
	
};

bool isValidNumber(const std::string &str, double &outValue)
{
	char *end = nullptr;
	outValue = std::strtod(str.c_str(), &end);
	return end != str.c_str() && *end == '\0'; // Ensure full string was parsed
}

std::vector<TokenCommand> parse(const char *input, std::string &errOut)
{
	std::vector<TokenCommand> tokens;
	std::istringstream stream(input);
	std::string token;
	errOut = "";

	while (stream >> token)
	{
		size_t i = 0;
	
		while (i < token.size())
		{
			// Handle symbols
			if (std::ispunct(token[i]) && token[i] != '_')
			{
				tokens.push_back({TokenType::Symbol, std::string(1, token[i])});
				++i;
			}
			// Handle numbers
			else if (std::isdigit(token[i]) || (token[i] == '.' && i + 1 < token.size() && std::isdigit(token[i + 1])))
			{
				size_t start = i;
				while (i < token.size() && (std::isdigit(token[i]) || token[i] == '.')) ++i;
				std::string numStr = token.substr(start, i - start);
	
				double numValue = 0.0;
				if (isValidNumber(numStr, numValue))
				{
					tokens.push_back({TokenType::Number, numStr, numValue});
				}
				else
				{
					errOut = "Error parsing number";
					return {};
					tokens.push_back({TokenType::Number, numStr, 0}); // Invalid number
				}
			}
			// Handle identifiers
			else if (std::isalpha(token[i]) || token[i] == '_')
			{
				size_t start = i;
				while (i < token.size() && (std::isalnum(token[i]) || token[i] == '_')) ++i;
				tokens.push_back({TokenType::Identifier, token.substr(start, i - start)});
			}
			// Skip unknown characters (e.g., spaces handled by `stream >> token`)
			else
			{
				++i;
			}
		}
	}

	return tokens;
}


std::string executeServerCommand(std::uint64_t cid, const char *command)
{
	Client *client = nullptr;
	int commandPermisionLevel = 0;

	if (cid)
	{
		client = getClientSafe(cid);
		if (!client) { return "Error, client not existing, " + std::to_string(cid); }
		commandPermisionLevel = client->playerData.otherPlayerSettings.commandPermisionLevel;
	}
	else
	{
		//command from the server console
		commandPermisionLevel = 3;
	}

	std::string err;

	std::vector<TokenCommand> tokens = parse(command, err);
	if (err != "") { return err; }

	//for (const auto &token : tokens)
	//{
	//	std::string type;
	//	switch (token.type)
	//	{
	//	case TokenType::Identifier: type = "Identifier"; break;
	//	case TokenType::Number:     type = "Number"; break;
	//	case TokenType::Symbol:     type = "Symbol"; break;
	//	}
	//
	//	std::cout << type << ": " << token.value;
	//	if (token.type == TokenType::Number)
	//	{
	//		std::cout << " (double: " << token.number << ")";
	//	}
	//	std::cout << '\n';
	//}

	//parse commands
	{
		int position = 0;

		auto isEof = [&]()
		{
			return position >= tokens.size();
		};

		auto consumeStringToken = [&](std::string s)
		{
			if (isEof()) { return false; }

			if (tokens[position].type == Identifier &&
				tokens[position].value == s)
			{
				position++;
				return true;
			}

			return false;
		};

		auto consumeNumber = [&](double *number = 0)
		{
			if (isEof()) { return false; }

			if (tokens[position].type == Number)
			{
				if (number) { *number = tokens[position].number; }
				position++;
				return true;
			}

			return false;
		};


		if (isEof()) return "";

		if (consumeStringToken("heal"))
		{
			if (!client)
			{
				return "No client was given for the command";
			}

			client->playerData.newLife.life = client->playerData.newLife.maxLife;
			return "Healed";

		}

		if (consumeStringToken("gamemode"))
		{
			if (!client)
			{
				return "No client was given for the command";
			}

			if (consumeStringToken("survival"))
			{
				client->playerData.otherPlayerSettings.gameMode = OtherPlayerSettings::SURVIVAL;
				updateOtherPlayerSettings(*client);

				return "Gamemode set to survival";
			}

			if (consumeStringToken("creative"))
			{
				client->playerData.otherPlayerSettings.gameMode = OtherPlayerSettings::CREATIVE;
				updateOtherPlayerSettings(*client);

				return "Gamemode set to creative";
			}

			return "Invalid command!";
		}

		if (consumeStringToken("give"))
		{
			if (consumeStringToken("effect"))
			{

				if (!client)
				{
					return "No client was given for the command!";
				}

				for (int i = 0; i < Effects::Effects_Count; i++)
				{
					std::string n(magic_enum::enum_name((Effects::EffectsNames)i).substr());


					if (consumeStringToken(n))
					{
						double number = 0;
						

						if (consumeNumber(&number))
						{

							client->playerData.effects.allEffects[i].timerMs = number * 1000;

							updatePlayerEffects(*client);

							return std::string("Applied effect: ") + n + " for " 
								+ std::to_string(number) + " secconds!";
						}
						else
						{
							return "Invalid command!";
						}


					}

					


				}

				
			}

			return "Invalid command!";
		}

		// Milestone G1: the world clock. /time alone reports it; after it, in
		// any order and any number (2026-11-26): a time of day (0..1, or
		// sunrise, day, noon, sunset, night, midnight; "set" before it is
		// optional), freeze (or stop) to hold the clock, unfreeze (or start)
		// to let it run, and length <minutes per day>. "/time noon freeze"
		// sets noon and holds it there. add <hours> (2026-11-26) moves the
		// clock that many hours, back when negative ("/time add -3"), over
		// midnight into the next or last day.
		if (consumeStringToken("time"))
		{
			auto &clock = getServerWorldClock();
			auto report = [&]()
			{
				char text[160] = {};
				// 0 is sunrise, 6:00.
				const float hours = std::fmod(clock.dayTime() * 24.f + 6.f, 24.f);
				std::snprintf(text, sizeof(text), "Time of day %.3f (%02d:%02d), day %d, %.1f minutes a day%s",
					clock.dayTime(), (int)hours, (int)(std::fmod(hours, 1.f) * 60.f),
					(int)(clock.worldSeconds / std::max(clock.dayLengthSeconds, 1.f)),
					clock.dayLengthSeconds / 60.f, clock.dayCycle ? "" : ", frozen");
				return std::string(text);
			};
			const char *usage = "Usage: /time [set] [0..1, sunrise, day, noon, sunset, night or midnight]"
				" [add <hours>] [freeze or unfreeze] [length <minutes>]";

			const struct { const char *name; float time; } named[] =
			{
				{"sunrise", 0.f}, {"day", 0.1f}, {"noon", 0.25f},
				{"sunset", 0.5f}, {"night", 0.6f}, {"midnight", 0.75f},
			};

			while (!isEof())
			{
				if (consumeStringToken("set")) { continue; }

				double number = 0;
				if (consumeNumber(&number))
				{
					if (number < 0 || number > 1) { return usage; }
					clock.setDayTime((float)number);
					serverWorldClockChanged() = true;
					continue;
				}

				bool isName = false;
				for (auto &n : named)
				{
					if (consumeStringToken(n.name))
					{
						clock.setDayTime(n.time);
						serverWorldClockChanged() = true;
						isName = true;
						break;
					}
				}
				if (isName) { continue; }

				if (consumeStringToken("add"))
				{
					// The tokenizer splits "-3" into the symbol '-' and the number 3.
					bool negative = false;
					if (!isEof() && tokens[position].type == Symbol
						&& (tokens[position].value == "-" || tokens[position].value == "+"))
					{
						negative = tokens[position].value == "-";
						position++;
					}
					double hours = 0;
					if (!consumeNumber(&hours) || hours > 24 * 365)
					{
						return "Usage: /time add <hours>, negative to go back";
					}
					if (negative) { hours = -hours; }
					clock.worldSeconds = std::max(0.0,
						clock.worldSeconds + hours / 24.0 * std::max(clock.dayLengthSeconds, 1.f));
					serverWorldClockChanged() = true;
					continue;
				}

				if (consumeStringToken("freeze") || consumeStringToken("stop"))
				{
					clock.dayCycle = 0;
					serverWorldClockChanged() = true;
					continue;
				}

				if (consumeStringToken("unfreeze") || consumeStringToken("start"))
				{
					clock.dayCycle = 1;
					serverWorldClockChanged() = true;
					continue;
				}

				if (consumeStringToken("length"))
				{
					double minutes = 0;
					if (!consumeNumber(&minutes) || minutes < 0.1 || minutes > 24 * 60)
					{
						return "Usage: /time length <minutes per day, 0.1 to 1440>";
					}
					// The same time of day at the new length.
					const float dayTime = clock.dayTime();
					const double days = std::floor(clock.worldSeconds / std::max(clock.dayLengthSeconds, 1.f));
					clock.dayLengthSeconds = (float)(minutes * 60);
					clock.worldSeconds = (days + dayTime) * clock.dayLengthSeconds;
					serverWorldClockChanged() = true;
					continue;
				}

				return usage;
			}

			return report();
		}

		// Milestone G1b: /lightning [distance in blocks], a strike that far from
		// the player who asked (40 by default), in a random direction.
		if (consumeStringToken("lightning"))
		{
			if (!client) { return "No client was given for the command"; }
			double distance = 40;
			consumeNumber(&distance);
			distance = std::clamp(distance, 0.0, 2000.0);
			const double angle = (std::rand() % 6283) / 1000.0;
			const glm::dvec3 at = client->playerData.entity.position;
			broadcastLightningStrike({(int)std::floor(at.x + std::cos(angle) * distance),
				(int)std::floor(at.z + std::sin(angle) * distance)});
			return "Lightning " + std::to_string((int)distance) + " blocks away";
		}

		// /tp x z puts the player on top of that column (the ground, or the
		// water's surface); /tp x y z puts their feet at y. Commas between
		// the numbers are fine, so a position copied from the map works.
		// /tp alone says where the player is.
		// Places (2026-11-26): /tp spawn goes to the world's spawn; /tp save
		// <name> keeps this spot under a name, /tp <name> goes back to it,
		// /tp list names them and /tp delete <name> forgets one. They are
		// the world's, in places.txt (WorldSaver::places).
		if (consumeStringToken("tp"))
		{
			if (!client) { return "No client was given for the command"; }

			auto teleportTo = [&](glm::dvec3 to)
			{
				client->playerData.entity.position = to;
				client->playerData.entity.lastPosition = to;
				sendTeleportPlayer(client->peer, cid, to, false);
			};
			WorldSaver *worldSaver = getServerWorldSaver();

			if (consumeStringToken("spawn"))
			{
				if (!isEof() || !worldSaver) { return "Usage: /tp spawn"; }
				// spawnPosition is the block the feet are in; they stand at y - 0.5.
				const glm::ivec3 s = worldSaver->spawnPosition;
				teleportTo({(double)s.x, s.y - 0.5, (double)s.z});
				return "Teleported to spawn, " + std::to_string(s.x) + ", " + std::to_string(s.y)
					+ ", " + std::to_string(s.z);
			}

			auto consumeName = [&](std::string &name)
			{
				if (isEof() || tokens[position].type != Identifier) { return false; }
				name = tokens[position].value;
				position++;
				return true;
			};
			const char *reserved[] = {"spawn", "save", "list", "delete"};
			auto isReserved = [&](const std::string &name)
			{
				for (auto r : reserved) { if (name == r) { return true; } }
				return false;
			};

			if (consumeStringToken("save"))
			{
				std::string name;
				if (!consumeName(name) || !isEof() || !worldSaver)
				{
					return "Usage: /tp save <name> (letters, digits and _)";
				}
				if (isReserved(name)) { return "\"" + name + "\" is a /tp word, pick another name"; }
				const glm::dvec3 at = client->playerData.entity.position;
				const bool existed = worldSaver->places.count(name) != 0;
				worldSaver->places[name] = at;
				worldSaver->savePlaces();
				const glm::ivec3 block = glm::floor(at + glm::dvec3(0.5));
				return std::string(existed ? "Moved " : "Saved ") + name + " to " + std::to_string(block.x) + ", "
					+ std::to_string(block.y) + ", " + std::to_string(block.z);
			}

			if (consumeStringToken("delete"))
			{
				std::string name;
				if (!consumeName(name) || !isEof() || !worldSaver) { return "Usage: /tp delete <name>"; }
				if (!worldSaver->places.erase(name)) { return "No place named " + name; }
				worldSaver->savePlaces();
				return "Deleted " + name;
			}

			if (consumeStringToken("list"))
			{
				if (!worldSaver || worldSaver->places.empty())
				{
					return "No places yet: /tp save <name> keeps this spot";
				}
				std::string text = "Places:";
				for (auto &p : worldSaver->places) { text += " " + p.first; }
				return text;
			}

			{
				const int start = position;
				std::string name;
				if (consumeName(name))
				{
					if (!isEof()) { return "Usage: /tp <name>"; }
					if (!worldSaver || !worldSaver->places.count(name))
					{
						return "No place named " + name + ": /tp save " + name + " keeps this spot, /tp list names them";
					}
					teleportTo(worldSaver->places[name]);
					return "Teleported to " + name;
				}
				position = start;
			}

			auto here = [&]()
			{
				const glm::dvec3 at = client->playerData.entity.position;
				char text[96] = {};
				const glm::ivec3 block = glm::floor(at + glm::dvec3(0.5));
				std::snprintf(text, sizeof(text), "You are at %d, %d, %d", block.x, block.y, block.z);
				return std::string(text);
			};
			if (isEof()) { return here(); }

			// The tokenizer splits "-12" into the symbol '-' and the number 12.
			auto consumeCoordinate = [&](double &out)
			{
				const int start = position;
				if (!isEof() && tokens[position].type == Symbol && tokens[position].value == ",") { position++; }
				bool negative = false;
				if (!isEof() && tokens[position].type == Symbol && tokens[position].value == "-")
				{
					negative = true;
					position++;
				}
				if (!consumeNumber(&out)) { position = start; return false; }
				if (negative) { out = -out; }
				return true;
			};

			double numbers[3] = {};
			int count = 0;
			while (count < 3 && consumeCoordinate(numbers[count])) { count++; }
			if (!isEof() || count < 2)
			{
				return "Usage: /tp <x> <z>, /tp <x> <y> <z>, /tp spawn, /tp <name>, /tp save <name>, /tp list";
			}

			// Block n spans n - 0.5 to n + 0.5, so a block's numbers are its
			// centre, and feet in block y stand at y - 0.5.
			const bool findGround = count == 2;
			const double x = std::round(numbers[0]);
			const double z = std::round(numbers[count - 1]);
			const double y = findGround ? CHUNK_HEIGHT : std::clamp(std::round(numbers[1]), 0.0, (double)CHUNK_HEIGHT) - 0.5;
			client->playerData.entity.position = {x, y, z};
			client->playerData.entity.lastPosition = {x, y, z};
			sendTeleportPlayer(client->peer, cid, {x, y, z}, findGround);

			char text[96] = {};
			if (findGround)
			{
				std::snprintf(text, sizeof(text), "Teleported to %d, %d", (int)x, (int)z);
			}
			else
			{
				std::snprintf(text, sizeof(text), "Teleported to %d, %d, %d", (int)x, (int)(y + 0.5), (int)z);
			}
			return std::string(text);
		}

		// /weather, /weather <clear, cloudy, rain, storm or snow> [seconds to change].
		if (consumeStringToken("weather"))
		{
			auto &clock = getServerWorldClock();
			if (isEof())
			{
				if (clock.weather == clock.nextWeather)
				{
					return std::string("Weather: ") + getWeatherName(clock.weather);
				}
				return std::string("Weather: ") + getWeatherName(clock.weather) + ", turning "
					+ getWeatherName(clock.nextWeather);
			}

			for (int i = 0; i < WEATHER_COUNT; i++)
			{
				if (consumeStringToken(getWeatherName(i)))
				{
					double seconds = 10;
					consumeNumber(&seconds);
					clock.startWeather(i, (float)std::max(seconds, 0.0));
					// It holds for a while before the server picks another.
					clock.secondsUntilChange = 10 * 60;
					serverWorldClockChanged() = true;
					return std::string("Weather turning ") + getWeatherName(i);
				}
			}

			return "Usage: /weather <clear, cloudy, rain, storm or snow> [seconds]";
		}

	}

	return "Invalid command!";

}

 