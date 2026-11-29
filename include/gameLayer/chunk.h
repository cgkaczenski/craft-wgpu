#pragma once
#include "blocks.h"
#include <bitset>
#include <glm/glm.hpp>

#include <metrics.h>
#include <gameplay/blocks/blocksWithData.h>
#include <platform/platformTools.h>
#define NOMINMAX

//https://www.geeksforgeeks.org/how-to-create-an-unordered_map-of-user-defined-class-in-cpp/
struct Ivec2Hash
{
	size_t operator()(const glm::ivec2 &in) const
	{
		int x = in.x;
		int z = in.y;

		size_t ret = 0;
		ret += x;
		ret += (z < 32);

		return ret;
	}
};

struct Renderer;

inline std::uint64_t getRegionId(int x, int z)
{
	std::uint64_t rez = 0;
	rez |= x;
	rez <<= 32;
	rez |= z;
	return rez;
}

inline void getRegionCenterFromId(std::uint64_t id, int &x, int &z)
{
	x = 0;
	z = 0;

	x |= (id >> 32);
	z |= (id);
}

struct ChunkData
{

	Block blocks[CHUNK_SIZE][CHUNK_SIZE][CHUNK_HEIGHT];


	//todo save it in the future,
	//unsigned char cachedBiomes[CHUNK_SIZE][CHUNK_SIZE];
	unsigned char flags[CHUNK_SIZE][CHUNK_SIZE] = {};
	float vegetation = 0;
	int regionCenterX = 0;
	int regionCenterZ = 0;
	// Milestone G1b: the chunk's biome (BiomesManager's index: desert,
	// plains, snow...), set when the chunk is generated or loaded (not saved:
	// computeChunkBiome works it out again), and sent to clients with the
	// chunk, for the weather's rain or snow.
	unsigned char biome = 1;

	void setBorderFlag(int x, int z)
	{
		flags[x][z] |= 0b1;
	}

	bool isBorder(int x, int z)
	{
		return flags[x][z] & 0b1;
	}

	int x, z;

	Block &unsafeGet(int x, int y, int z)
	{
		return blocks[x][z][y];
	}

	//unsigned char &unsafeGetCachedBiome(int x, int z)
	//{
	//	return cachedBiomes[x][z];
	//}

	void clear()
	{
		memset(blocks, 0, sizeof(blocks));
	}

	Block *safeGet(glm::ivec3 b)
	{
		return safeGet(b.x, b.y, b.z);
	}

	Block *safeGet(int x, int y, int z)
	{
		if (x < 0 || y < 0 || z < 0 || x >= CHUNK_SIZE || z >= CHUNK_SIZE || y >= CHUNK_HEIGHT)
		{
			return nullptr;
		}
		else
		{
			return &unsafeGet(x, y, z);
		}
	}

	void clearLightLevels();
};

#define DECLARE_FLAG(N, I)	bool is##N () { return flags[ I ]; } \
void set##N (bool flag) { flags[ I ] = flag; }


struct TransparentCandidate
{
	glm::ivec3 position;
	float distance;
};


//this is for the client
struct Chunk
{
	Chunk()
	{
		setDirty(true);
		setDirtyTransparency(true);
	}

	ChunkData data;
	Block chunkLod1[CHUNK_SIZE / 2][CHUNK_SIZE / 2][CHUNK_HEIGHT / 2]{};

	BlocksWithDataHolder blockData;


	// How many opaque faces, transparent faces and lights the chunk last
	// uploaded to wgpuWorld.
	size_t elementCountSize = 0;
	size_t transparentElementCountSize = 0;
	size_t lightsElementCountSize = 0;

	unsigned char currentLod = 0;
	// Goes up each time the chunk's opaque faces are uploaded again
	// (sendDataToOpenGL): what is drawn changed, so anything worked out from
	// the blocks for drawing (Renderer's grass cells) is out of date. The
	// dirty flag can't tell: a chunk is often baked again before the
	// renderer gets to see it dirty.
	unsigned int geometryVersion = 0;
	std::bitset<16> flags = {};
	
	DECLARE_FLAG(Dirty, 0);
	DECLARE_FLAG(DirtyTransparency, 1);
	DECLARE_FLAG(NeighbourToLeft, 2);
	DECLARE_FLAG(NeighbourToRight, 3);
	DECLARE_FLAG(NeighbourToFront, 4);
	DECLARE_FLAG(NeighbourToBack, 5);
	DECLARE_FLAG(NeighbourToBackLeft, 6);
	DECLARE_FLAG(NeighbourToBackRight, 7);
	DECLARE_FLAG(NeighbourToFrontLeft, 8);
	DECLARE_FLAG(NeighbourToFrontRight, 9);
	DECLARE_FLAG(DontDrawYet, 10);
	DECLARE_FLAG(Culled, 11);
	// Optimization roadmap O1: a worker is baking a copy of this chunk (it
	// is not handed out again until the result is in), and: the player
	// edited a block here this frame, so it bakes in the frame, as before.
	DECLARE_FLAG(Baking, 12);
	DECLARE_FLAG(BakeNow, 13);


	void clear()
	{
		memset(data.blocks, 0, sizeof(data.blocks));
	}

	Block &unsafeGet(int x, int y, int z)
	{
		return data.blocks[x][z][y];
	}

	Block &unsafeGet(int x, int y, int z, int lod)
	{
		if (lod == 0)
		{
			return data.blocks[x][z][y];
		}
		else if(lod == 1)
		{
			return chunkLod1[x][z][y];
		}
		else
		{
			permaAssertComment(0, "unsafe get wrong lod");
		}
	}

	Block *safeGet(int x, int y, int z);

	//returns true if it changed anything, it will also return true if the newly baked
	//geometry is 0 because that means that it took very little time.
	bool bake(Chunk *left, Chunk *right, Chunk *front, Chunk *back,
		Chunk *frontLeft, Chunk *frontRight, Chunk *backLeft, Chunk *backRight,
		glm::ivec3 playerPosition,
		std::vector<TransparentCandidate> &transparentCandidates,
	std::vector<int> &opaqueGeometry,
	std::vector<int> &transparentGeometry,
	std::vector<glm::ivec4> &lights, int lod, Renderer &renderer);

	bool bakeAndDontSendDataToOpenGl(Chunk *left, Chunk *right, Chunk *front, Chunk *back,
		Chunk *frontLeft, Chunk *frontRight, Chunk *backLeft, Chunk *backRight,
		glm::ivec3 playerPosition,
		std::vector<TransparentCandidate> &transparentCandidates,
		std::vector<int> &opaqueGeometry,
		std::vector<int> &transparentGeometry,
		std::vector<glm::ivec4> &lights,
		bool &updateGeometry, 
		bool &updateTransparency, int lod, Renderer &renderer
	);

	void sendDataToOpenGL(bool geometry, bool transparent,
		std::vector<TransparentCandidate> &transparentCandidates,
		std::vector<int> &opaqueGeometry,
		std::vector<int> &transparentGeometry,
		std::vector<glm::ivec4> &lights
	);

	bool shouldBake(Chunk *left, Chunk *right, Chunk *front, Chunk *back,
		Chunk *frontLeft, Chunk *frontRight, Chunk *backLeft, Chunk *backRight, int lod);

	bool forShureShouldntbake(int lod);

	//todo update or remove
	bool shouldBakeOnlyBecauseOfTransparency(Chunk *left, Chunk *right, Chunk *front, Chunk *back);

	void createGpuData();

	void clearGpuData();

	void removeBlockDataFromThisPos(Block lastBlock, std::uint8_t x, 
		std::uint8_t y, std::uint8_t z);

	std::vector<unsigned char> getExtraDataForThisPosAndRemoveIt(Block lastBlock, std::uint8_t x,
		std::uint8_t y, std::uint8_t z);

	//the block already needs to be there!
	void addExtraDataToBlock(std::vector<unsigned char> &data, unsigned char x, unsigned char y, unsigned char z);
};

#undef DECLARE_FLAG

// Optimization roadmap O2: whether bakes merge a chunk's matching block
// faces into rectangles (Chunk::bake's mergeFaces). The greedyMeshing
// setting, off while the PSX look is on; Renderer sets it each frame and
// rebakes the loaded chunks when it changes. Safe from the bake threads.
void setGreedyMeshingActive(bool on);
bool greedyMeshingActive();
// O2's counts since the last call, for the shutdown log.
void printGreedyMeshingStats();
