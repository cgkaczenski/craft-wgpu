#include "multyPlayer/chunkSaver.h"
#include <glm/vec2.hpp>
#include <filesystem>
#include <iostream>
#include <multyPlayer/serverChunkStorer.h>
#include <cmath>
#include <safeSave.h>
#include <multyPlayer/packet.h>
#include <sstream>
#include <algorithm>
#include <cstdio>
#include <glm/glm.hpp>
#include <gameplay/items.h>

constexpr unsigned int CHUNK_PACK = 4;

constexpr int chunkDataSize = CHUNK_SIZE * CHUNK_HEIGHT * CHUNK_SIZE * sizeof(Block);
constexpr int headDist = 1 + (CHUNK_PACK * CHUNK_PACK * sizeof(glm::ivec2));

//////////////////////Chunks//format/////////////////////////////////////////
//
//	(     char     ) (			glm::ivec2 8bytes		 ) ( unsigned char ) ( unsigned char )
//	/* 1 element  */ /* CHUNK_PACK*CHUNK_PACK elements	*/ /*  1 element  */ /*chunkDataSize*/
//	/*chunks count*/ /*			Chunk positions			*/ /* fully loaded*/ /* chunk data  */
//
/////////////////////////////////////////////////////////////////////////////



glm::ivec2 determineFilePos(glm::ivec2 chunkPos)
{
	glm::vec2 floatPos = chunkPos;
	floatPos /= CHUNK_PACK;
	const glm::ivec2 filePos = {floorf(floatPos.x), floorf(floatPos.y)};
	return filePos;
}


void saveEntityIntoOppenedFile(std::ofstream &f)
{

}


template<class T>
void saveOneEntityTypeIntoOpenFile(std::ofstream &f, T &entityContainer)
{
	for (auto &e : entityContainer)
	{
		e.second.appendDataToDisk(f, e.first);
	}
}

void saveAllEntitiesIntoOpenFile(std::ofstream &f, EntityData &entityData)
{

	//todo generalize !!!!
	saveOneEntityTypeIntoOpenFile(f, entityData.droppedItems);
	saveOneEntityTypeIntoOpenFile(f, entityData.zombies);
	saveOneEntityTypeIntoOpenFile(f, entityData.pigs);
	saveOneEntityTypeIntoOpenFile(f, entityData.cats);


}

//todo if the loading chunk fails we should not load the entities there and rather delete those files if exist!!
bool WorldSaver::loadChunk(ChunkData &c)
{


	{
		const glm::ivec2 pos = {c.x, c.z};

		std::string fileName;
		fileName.reserve(256);
		fileName = savePath;
		fileName += "/c";
		fileName += std::to_string(pos.x);
		fileName += '_';
		fileName += std::to_string(pos.y);
		fileName += ".chz";

		std::vector<unsigned char> data;
		if (sfs::readEntireFile(data, fileName.c_str()) != sfs::noError) 
		{
			//return 0; 
		}
		else
		{
			size_t newSize = 0;
			char *newData = (char*)unCompressData((char*)data.data(), data.size(), newSize);

			if (newData)
			{
				defer([&] { delete[] newData; });

				static_assert(sizeof(c.blocks) == chunkDataSize);
				if (newSize != chunkDataSize)
				{
					std::cout << "Server error chunk file corupted size!\n";
					return 0;
				}

				memcpy(c.blocks, newData, newSize);
				c.clearLightLevels();
				return 1;
			}
			else
			{
				std::cout << "Server error chunk file corupted!\n";
				return 0;
			}

		}


	}


	//old implemenetation

	glm::ivec2 filePos = determineFilePos({c.x, c.z});

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(filePos.x);
	fileName += '_';
	fileName += std::to_string(filePos.y);
	fileName += ".chunks";

	//bool zippedVersion = 0;

	if (!std::filesystem::exists(fileName))
	{
		//try the zipped version first

		//fileName += 'z';

		return 0;
		//if (!std::filesystem::exists(fileName))
		//{
		//	return 0;
		//}
		//else
		//{
		//	zippedVersion = true;
		//}

	}

	//if (zippedVersion)
	//{
	//	std::vector<unsigned char> data;
	//	if (sfs::readEntireFile(data, fileName.c_str()) != sfs::noError) { return 0; };
	//
	//	size_t newDataSize = 0;
	//	char* newData = (char*)unCompressData((char*)data.data(), data.size(), newDataSize);
	//	defer([&] { std::cout << "Deffer works!!\n"; delete[] newData; }); //todo check that defer works!
	//
	//	if (!newData)
	//	{
	//		//todo report error here
	//		std::cout << "Server Error: corupted chunk!!!!\n";
	//		return 0;
	//	}
	//
	//	std::string_view view(newData, newDataSize);
	//	std::basic_stringbuf<char> buf(view.data(), std::ios::in);
	//	std::istream f(&buf);
	//
	//	f.seekg(0);
	//
	//	char count = 0;
	//	f.read(&count, 1);
	//
	//	if (count > CHUNK_PACK * CHUNK_PACK)
	//	{
	//		//todo error report.
	//		std::cout << "Corrupted file size bigger";
	//		return 0;
	//	}
	//
	//	glm::ivec2 positions[CHUNK_PACK * CHUNK_PACK];
	//
	//	f.read((char *)positions, count * sizeof(glm::ivec2));
	//
	//	//then we see if that chunk was already loaded
	//	int loadIndex = -1;
	//	for (int i = 0; i < count; i++)
	//	{
	//		if (positions[i] == glm::ivec2{c.x, c.z})
	//		{
	//			loadIndex = i;
	//			break;
	//		}
	//	}
	//
	//	if (loadIndex == -1)
	//	{
	//		//chunk file exists but there is no such chunk generate new chunk...
	//		return 0;
	//	}
	//
	//	loadChunkAtIndex(f, c, loadIndex);
	//	c.clearLightLevels();
	//
	//
	//	return 1;
	//}
	//else
	{
		//if it does exist, we first read it's content
		std::fstream f(fileName, std::ios::in | std::ios::out | std::ios::binary);

		f.seekg(0);

		char count = 0;
		f.read(&count, 1);

		if (count > CHUNK_PACK * CHUNK_PACK)
		{
			//todo error report.
			std::cout << "Corrupted file size bigger";
			return 0;
		}

		glm::ivec2 positions[CHUNK_PACK * CHUNK_PACK];

		f.read((char *)positions, count * sizeof(glm::ivec2));

		//then we see if that chunk was already loaded
		int loadIndex = -1;
		for (int i = 0; i < count; i++)
		{
			if (positions[i] == glm::ivec2{c.x, c.z})
			{
				loadIndex = i;
				break;
			}
		}

		if (loadIndex == -1)
		{
			//chunk file exists but there is no such chunk generate new chunk...
			f.close();
			return 0;
		}

		loadChunkAtIndex(f, c, loadIndex);
		c.clearLightLevels();


		f.close();
		return 1;
	}


}

void WorldSaver::saveChunk(ChunkData &c)
{

	const glm::ivec2 pos = {c.x, c.z};

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(pos.x);
	fileName += '_';
	fileName += std::to_string(pos.y);
	fileName += ".chz";

	std::fstream f;
	f.open(fileName, std::ios::out | std::ios::binary | std::ios::trunc);
	if (!f.is_open())
	{
		std::cout << "Server error saving chunk cant open file!!!\n";
	}
	defer([&] { f.close(); });

	size_t newSize = 0;
	char *newData = (char*)compressDataForce((char*)&c.blocks, sizeof(c.blocks), newSize);
	static_assert(sizeof(c.blocks) == chunkDataSize);

	if (!newData)
	{
		std::cout << "Server error saving chunk, cant compress data!!!\n";
		return;
	}
	defer([&] { delete[] newData; });

	f.write(newData, newSize);

	return;

	/*
	{
		//old implementation
		const glm::ivec2 pos = {c.x, c.z};
		const glm::ivec2 filePos = determineFilePos(pos);

		std::string fileName;
		fileName.reserve(256);
		fileName = savePath;
		fileName += "/c";
		fileName += std::to_string(filePos.x);
		fileName += '_';
		fileName += std::to_string(filePos.y);
		fileName += ".chunks";


		if (!std::filesystem::exists(fileName))
		{
			//if the chunk doesn't exist, we create it
			std::fstream f;
			f.open(fileName, std::ios::out | std::ios::binary);

			unsigned char fillData = 0xFF;

			char count = 1;

			f.write(&count, 1);

			for (int i = 0; i < CHUNK_PACK * CHUNK_PACK * sizeof(glm::ivec2); i++)
			{
				f.write((char *)&fillData, sizeof(fillData));
			}

			f.seekp(1);
			//f.seekg(1);

			f.write((char *)&pos, sizeof(pos));

			appendChunkDataInFile(f, c);

			f.close();
		}
		else
		{
			//if it does exist, we first read it's content
			std::fstream f(fileName, std::ios::in | std::ios::out | std::ios::binary);

			f.seekg(0);

			char count = 0;
			f.read(&count, 1);

			if (count > CHUNK_PACK * CHUNK_PACK)
			{
				//todo error report.
				//todo probably try to recreate this chunk?
				std::cout << "corrupted file bigger while saving\n";
			}

			glm::ivec2 positions[CHUNK_PACK * CHUNK_PACK];

			f.read((char *)positions, count * sizeof(glm::ivec2));

			//then we see if that chunk was already loaded
			int loadIndex = -1;
			for (int i = 0; i < count; i++)
			{
				if (positions[i] == pos)
				{
					loadIndex = i;
					break;
				}
			}

			if (loadIndex != -1)
			{
				saveChunkDataInFile(f, c, loadIndex);
			}
			else
			{
				//we add the new chunk
				f.seekp(0, std::ios_base::beg);
				count++;
				f.write(&count, 1);

				f.seekp(1 + (count - 1) * sizeof(glm::ivec2), std::ios_base::beg);
				f.write((char *)&pos, sizeof(glm::ivec2));

				appendChunkDataInFile(f, c);
			}

			//const char* test = "12345678";
			//f.write(test, 8);
			//f.write((char*)&pos.x, sizeof(pos.x));
			f.close();
		}

	};
	*/
}

void WorldSaver::saveChunkBlockData(SavedChunk &c)
{
	const glm::ivec2 pos = {c.chunk.x, c.chunk.z};
	const glm::ivec2 filePos = (pos);

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(filePos.x);
	fileName += '_';
	fileName += std::to_string(filePos.y);
	fileName += ".block";

	std::vector<unsigned char> data;
	c.blockData.formatBlockData(data, pos.x, pos.y);
	
	if (data.empty())
	{
		std::filesystem::remove(fileName);
	}
	else
	{
		std::ofstream f;
		f.open(fileName, std::ios::binary | std::ios::trunc);

		if (f.is_open())
		{

			f.write((char *)data.data(), data.size());

			f.close();
		}
	}
	

}

bool fileIsEmpty(std::ifstream &f)
{
	return f.peek() == std::ifstream::traits_type::eof();
}

void WorldSaver::loadEntityData(EntityData &entityData,
	glm::ivec2 chunkPosition)
{
	const glm::ivec2 pos = {chunkPosition};
	const glm::ivec2 filePos = (pos);

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(filePos.x);
	fileName += '_';
	fileName += std::to_string(filePos.y);
	fileName += ".entity";

	std::ifstream f(fileName, std::ios::binary);

	if (f.is_open())
	{

		if(!fileIsEmpty(f))
		while (!f.eof())
		{
			Marker m = 0;
			bool success = 0;
			if (readMarker(f, m))
			{
				if (m != 0)
				{
					std::uint64_t eid = 0;
					if (success = (readEntityId(f, eid) && eid != 0))
					{

						switch (m)
						{

						case Markers::droppedItem:
						{
							DroppedItemServer item;
							if (success = item.loadFromDisk(f))
							{
								entityData.droppedItems.insert({eid,item});
							}
						}
						break;


						default:
						success = false;
						};


					}
				}else
				{
					success = false;
				}

			}
			else
			{
				break;
			}

			if (!success)
			{
				std::cout << "file corupted!\n";
				break;
			}

		}
			
		f.close();

	}
	


}

void WorldSaver::loadBlockData(SavedChunk &c)
{
	const glm::ivec2 pos = {c.chunk.x, c.chunk.z};
	const glm::ivec2 filePos = (pos);

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(filePos.x);
	fileName += '_';
	fileName += std::to_string(filePos.y);
	fileName += ".block";

	std::vector<unsigned char> data;
	sfs::readEntireFile(data, fileName.c_str());
	
	if (data.size())
	{
		c.blockData.loadBlockData(data, pos.x, pos.y);
	}
	else
	{
		c.blockData = {};
	}

}

void WorldSaver::saveEntitiesForChunk(SavedChunk &c)
{
	const glm::ivec2 pos = {c.chunk.x, c.chunk.z};
	const glm::ivec2 filePos = (pos);

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(filePos.x);
	fileName += '_';
	fileName += std::to_string(filePos.y);
	fileName += ".entity";

	std::ofstream f;
	f.open(fileName, std::ios::binary | std::ios::trunc);

	if (f.is_open())
	{
		saveAllEntitiesIntoOpenFile(f, c.entityData);

		if (f.tellp() == 0)
		{
			f.close();
			f = {};

			std::error_code e;
			std::filesystem::remove(fileName, e);
		}
		else
		{
			f.close();
		}

	}


}

//todo
void WorldSaver::appendEntitiesForChunk(glm::ivec2 chunkPos)
{

	const glm::ivec2 filePos = (chunkPos);

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/c";
	fileName += std::to_string(filePos.x);
	fileName += '_';
	fileName += std::to_string(filePos.y);
	fileName += ".entity";

	std::ofstream f;
	f.open(fileName, std::ios::binary | std::ios::app);

	if (f.is_open())
	{


		f.close();
	}

}

void WorldSaver::saveChunkDataInFile(std::fstream &f, ChunkData &c, int index)
{
	f.seekp(headDist + (chunkDataSize * index), std::ios_base::beg);
	f.write((char *)c.blocks, chunkDataSize);
}

void WorldSaver::appendChunkDataInFile(std::fstream &f, ChunkData &c)
{
	f.seekp(0, std::ios_base::end);
	f.write((char *)c.blocks, chunkDataSize);
}

void WorldSaver::loadChunkAtIndex(std::fstream &f, ChunkData &c, int index)
{
	f.seekg(headDist + (chunkDataSize * index), std::ios_base::beg);
	f.read((char *)c.blocks, chunkDataSize);
}

void WorldSaver::loadChunkAtIndex(std::istream &f, ChunkData &c, int index)
{
	f.seekg(headDist + (chunkDataSize * index), std::ios_base::beg);
	f.read((char *)c.blocks, chunkDataSize);
}

void WorldSaver::saveEntityId(std::uint64_t eid)
{
	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/eid.bin";
	std::ofstream f;
	f.open(fileName, std::ios::binary | std::ios::trunc);

	appendData(f, &eid, sizeof(eid));

	f.close();
}

//todo try to recover if fails
bool WorldSaver::loadEntityId(std::uint64_t &eid)
{

	std::string fileName;
	fileName.reserve(256);
	fileName = savePath;
	fileName += "/eid.bin";
	std::ifstream f;
	f.open(fileName, std::ios::binary);
	bool success = 0;

	if (f.is_open())
	{
		success = readData(f, &eid, sizeof(eid));
		f.close();
	}

	return success;
}


// Milestone G1: clock.bin is a version, the size of WorldClock, then the
// WorldClock. A file of another version or size is ignored (a new clock).
static constexpr std::uint32_t worldClockFileVersion = 1;

void WorldSaver::saveWorldClock(const WorldClock &clock)
{
	std::string fileName = savePath + "/clock.bin";
	std::ofstream f(fileName, std::ios::binary | std::ios::trunc);
	if (!f.is_open()) { return; }

	std::uint32_t header[2] = {worldClockFileVersion, (std::uint32_t)sizeof(WorldClock)};
	WorldClock copy = clock;
	appendData(f, header, sizeof(header));
	appendData(f, &copy, sizeof(copy));
}

bool WorldSaver::loadWorldClock(WorldClock &clock)
{
	std::string fileName = savePath + "/clock.bin";
	std::ifstream f(fileName, std::ios::binary);
	if (!f.is_open()) { return false; }

	std::uint32_t header[2] = {};
	if (!readData(f, header, sizeof(header))) { return false; }
	if (header[0] != worldClockFileVersion || header[1] != sizeof(WorldClock)) { return false; }

	WorldClock loaded;
	if (!readData(f, &loaded, sizeof(loaded))) { return false; }
	if (!std::isfinite(loaded.worldSeconds) || loaded.dayLengthSeconds < 1
		|| loaded.weather >= WEATHER_COUNT || loaded.nextWeather >= WEATHER_COUNT)
	{
		return false;
	}

	clock = loaded;
	return true;
}


// lastSpot.txt: "x y z bodyX bodyZ lookX lookY lookZ" on one line.
void WorldSaver::saveLastSpot(const LastSpot &spot)
{
	std::string fileName = savePath + "/lastSpot.txt";
	std::ofstream f(fileName, std::ios::trunc);
	if (!f.is_open()) { return; }
	char line[256] = {};
	std::snprintf(line, sizeof(line), "%.3f %.3f %.3f %.4f %.4f %.4f %.4f %.4f\n",
		spot.position.x, spot.position.y, spot.position.z,
		spot.bodyOrientation.x, spot.bodyOrientation.y,
		spot.lookDirectionAnimation.x, spot.lookDirectionAnimation.y, spot.lookDirectionAnimation.z);
	f << line;
}

bool WorldSaver::loadLastSpot(LastSpot &spot)
{
	std::ifstream f(savePath + "/lastSpot.txt");
	if (!f.is_open()) { return false; }

	LastSpot loaded;
	f >> loaded.position.x >> loaded.position.y >> loaded.position.z;
	if (!f) { return false; }
	if (!std::isfinite(loaded.position.x) || !std::isfinite(loaded.position.y) || !std::isfinite(loaded.position.z))
	{
		return false;
	}
	loaded.position.y = std::clamp(loaded.position.y, -0.5, (double)CHUNK_HEIGHT);

	// The look is optional: without it, the default.
	LastSpot look;
	f >> look.bodyOrientation.x >> look.bodyOrientation.y
		>> look.lookDirectionAnimation.x >> look.lookDirectionAnimation.y >> look.lookDirectionAnimation.z;
	if (f && glm::length(look.bodyOrientation) > 0.001f && glm::length(look.lookDirectionAnimation) > 0.001f
		&& std::isfinite(look.bodyOrientation.x + look.bodyOrientation.y)
		&& std::isfinite(look.lookDirectionAnimation.x + look.lookDirectionAnimation.y + look.lookDirectionAnimation.z))
	{
		loaded.bodyOrientation = glm::normalize(look.bodyOrientation);
		loaded.lookDirectionAnimation = glm::normalize(look.lookDirectionAnimation);
	}

	spot = loaded;
	return true;
}

// inventory.bin: a header (magic, version, hotbar slot, payload size), then
// the inventory as it goes over the network (PlayerInventory::formatIntoData)
// and the three armour slots, which that leaves out. Written to a temporary
// file first, so a crash mid-write keeps the last good save.
static constexpr std::uint32_t inventoryFileMagic = 0x56494F43; // "COIV"
static constexpr std::uint32_t inventoryFileVersion = 1;

void WorldSaver::savePlayerInventory(PlayerInventory &inventory, int hotbarSlot)
{
	std::vector<unsigned char> payload;
	inventory.formatIntoData(payload);
	inventory.headArmour.formatIntoData(payload);
	inventory.chestArmour.formatIntoData(payload);
	inventory.bootsArmour.formatIntoData(payload);

	std::string fileName = savePath + "/inventory.bin";
	std::string tmpName = fileName + ".tmp";
	{
		std::ofstream f(tmpName, std::ios::binary | std::ios::trunc);
		if (!f.is_open()) { return; }
		std::uint32_t header[4] = {inventoryFileMagic, inventoryFileVersion,
			(std::uint32_t)std::clamp(hotbarSlot, 0, 8), (std::uint32_t)payload.size()};
		f.write((const char *)header, sizeof(header));
		f.write((const char *)payload.data(), payload.size());
		if (!f) { return; }
	}
	std::error_code err;
	std::filesystem::rename(tmpName, fileName, err);
}

bool WorldSaver::loadPlayerInventory(PlayerInventory &inventory, int &hotbarSlot)
{
	std::ifstream f(savePath + "/inventory.bin", std::ios::binary);
	if (!f.is_open()) { return false; }

	std::uint32_t header[4] = {};
	f.read((char *)header, sizeof(header));
	if (!f || header[0] != inventoryFileMagic || header[1] != inventoryFileVersion) { return false; }
	if (header[3] == 0 || header[3] > 1024 * 1024) { return false; }

	std::vector<unsigned char> payload(header[3]);
	f.read((char *)payload.data(), payload.size());
	if (!f) { return false; }

	PlayerInventory loaded;
	if (!loaded.readFromData(payload.data(), payload.size())) { return false; }

	// The armour after the inventory: find where the inventory ended by
	// writing it again (the format has no lengths of its own).
	std::vector<unsigned char> again;
	loaded.formatIntoData(again);
	size_t at = again.size();
	Item *armour[3] = {&loaded.headArmour, &loaded.chestArmour, &loaded.bootsArmour};
	for (Item *a : armour)
	{
		if (at >= payload.size()) { break; }
		int read = a->readFromData(payload.data() + at, payload.size() - at);
		if (read <= 0) { *a = {}; break; }
		at += read;
	}

	// An item left on the cursor goes back into the inventory where it fits.
	if (loaded.heldInMouse.type && loaded.heldInMouse.counter)
	{
		Item held = loaded.heldInMouse;
		loaded.heldInMouse = {};
		loaded.tryPickupItem(held);
	}

	loaded.sanitize();
	loaded.revisionNumber = 0;
	inventory = loaded;
	hotbarSlot = std::clamp((int)header[2], 0, 8);
	return true;
}

void WorldSaver::savePlaces()
{
	std::ofstream f(savePath + "/places.txt", std::ios::trunc);
	if (!f.is_open()) { return; }
	f << "# /tp places: name x y z (feet)\n";
	for (auto &p : places)
	{
		char line[256] = {};
		std::snprintf(line, sizeof(line), "%s %.2f %.2f %.2f\n", p.first.c_str(),
			p.second.x, p.second.y, p.second.z);
		f << line;
	}
}

void WorldSaver::loadPlaces()
{
	places.clear();
	std::ifstream f(savePath + "/places.txt");
	if (!f.is_open()) { return; }

	std::string line;
	while (std::getline(f, line))
	{
		if (line.empty() || line[0] == '#') { continue; }
		std::istringstream in(line);
		std::string name;
		glm::dvec3 p = {};
		if (in >> name >> p.x >> p.y >> p.z && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
		{
			places[name] = p;
		}
	}
}
