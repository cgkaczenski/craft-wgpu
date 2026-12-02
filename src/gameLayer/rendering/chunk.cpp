#include <chunk.h>
#include <rendering/renderer.h>
#include <rendering/wgpuWorld.h>
#include <blocksLoader.h>
#include <lightSystem.h>
#include <iostream>
#include <platformTools.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <gameplay/entity.h>

#undef max
#undef min

constexpr int halfBottomStartGeometry = 36;
constexpr int cornerUpStartGeometry = 40;
constexpr int topHalfStartGeometry = 48;
constexpr int topHalfBottomPartStartGeometry = 52;
constexpr int frontalMiddleTopPieceStartGeometry = 56;
constexpr int slabTopFace = 60; //in the middle
constexpr int slabTopSides = 61;
constexpr int slabFaceUnderside = 65; //in the middle
constexpr int wallsInnerFace = 66;
constexpr int wallsBottomPart = 70;
constexpr int wallsSideParts = 74;
constexpr int lod1Parts = 82;
constexpr int decalsGeometry = 88;


Block *Chunk::safeGet(int x, int y, int z)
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



void arangeData(std::vector<int> &currentVector)
{
	glm::ivec4 *geometryArray = reinterpret_cast<glm::ivec4 *>(currentVector.data());
	permaAssertComment(currentVector.size() % 4 == 0, "baking vector corrupted...");
	size_t numElements = currentVector.size() / 4;

	// Custom comparator function for sorting
	auto comparator = [](const glm::ivec4 &a, const glm::ivec4 &b)
	{
		int firstPart = ((short *)&a.x)[0];
		int secondPart = ((short *)&b.x)[0];

		//return firstPart < secondPart;

		if (firstPart != secondPart)
			return firstPart < secondPart;
		else
		{
			firstPart = ((short *)&a.x)[1];
			secondPart = ((short *)&b.x)[1];
			return firstPart < secondPart;
		};

	};

	// Sort the array of glm::ivec4
	std::sort(geometryArray, geometryArray + numElements, comparator);

}

// Optimization roadmap O2: greedy meshing.
static std::atomic<bool> greedyMeshingOn{true};
void setGreedyMeshingActive(bool on) { greedyMeshingOn.store(on); }
bool greedyMeshingActive() { return greedyMeshingOn.load(); }

// Merges a chunk's baked faces that look the same and lie side by side into
// rectangles, after the bake (arangeData). Only a cube's six faces, at full
// detail (orientations 0-5) or half (lod1Parts + 0-5), and not water's or a
// texture that spans several blocks (its slice is picked per block). Two
// faces merge when everything the shader reads from them is the same: the
// shape, texture and colour (the first int) and the light, flags and AO
// pattern (the third, less its y). The merged face is the first block's,
// with its size, one less each way, in bits 8-13 of the third int (free on
// everything but water) and 13-15 of the first (the shape is 13 bits): U
// (4 bits, up to 16) and V (5 bits, up to 32). U and V are x and z on a top
// or bottom, x (front, back) or z (left, right) and y up a side; a half-
// detail face counts its own blocks, two a side. chunkFaces.wgsl's
// faceVertex stretches the corners and the texture to match, and
// unmergeFace takes each pixel back to its own block. The merged faces go
// first, then the rest in the order they were in (the far tufts stay last,
// as wgpuWorld's setChunkFaces needs).
// The counts for the shutdown line (printGreedyMeshingStats).
static std::atomic<uint64_t> greedyFacesIn{0}, greedyFacesOut{0}, greedyCubeFaces{0}, greedySpanned{0};

void printGreedyMeshingStats()
{
	const uint64_t in = greedyFacesIn.exchange(0), out = greedyFacesOut.exchange(0);
	if (!in) { return; }
	std::cout << "greedy meshing (O2): " << in << " faces baked became " << out << " (" << (100.0 * out / in)
		<< "%); " << greedyCubeFaces.exchange(0) << " were cube faces it could merge, "
		<< greedySpanned.exchange(0) << " cube faces left alone for a spanned texture\n";
}

// A face the bake marks to leave unmerged (a grass decal may lie on it):
// bit 13 of the third int, one of the size's bits, so only set when
// mergeFaces will run and clear it.
constexpr int keepApartBit = 1 << 13;

static void mergeFaces(std::vector<int> &faces, int chunkX, int chunkZ)
{
	const int count = (int)(faces.size() / 4);
	if (count == 0) { return; }

	// The cells: per detail level and cube face, a slice index n, then U,
	// then V (V fastest). Full detail: 16 x 16 x 256 cells a face; half:
	// 8 x 8 x 128.
	constexpr int fullCells = CHUNK_SIZE * CHUNK_SIZE * CHUNK_HEIGHT;
	constexpr int halfCells = fullCells / 8;
	constexpr int maxU = 16;
	constexpr int maxV = 32;
	auto regionStart = [&](int level, int side) { return level == 0 ? side * fullCells : 6 * fullCells + side * halfCells; };

	thread_local std::vector<int> grid;   // a face's index per cell, -1 none
	thread_local std::vector<int> cells;  // the cells set this time
	thread_local std::vector<uint8_t> placed;
	thread_local std::vector<int> out;
	if (grid.empty()) { grid.assign(6 * fullCells + 6 * halfCells, -1); }
	cells.clear();
	placed.assign(count, 0);

	struct Dims { int n, u, v; };
	auto dimsOf = [](int level, int side) -> Dims
	{
		const int s = level == 0 ? CHUNK_SIZE : CHUNK_SIZE / 2;
		const int h = level == 0 ? CHUNK_HEIGHT : CHUNK_HEIGHT / 2;
		if (side == 2 || side == 3) { return {h, s, s}; }
		return {s, s, h};
	};

	for (int i = 0; i < count; i++)
	{
		const int first = faces[i * 4];
		const int third = faces[i * 4 + 2];
		const int shape = first & 0xFFFF;
		if (shape & 0xE000) { continue; }
		int level = 0, side = shape;
		if (shape >= lod1Parts && shape < lod1Parts + 6) { level = 1; side = shape - lod1Parts; }
		else if (shape >= 6) { continue; }
		if ((third >> 24) & 1) { continue; }          // water
		// Marked by the bake to stay apart: the mark cleared, the face kept.
		if (third & keepApartBit) { faces[i * 4 + 2] &= ~keepApartBit; continue; }
		if (third & 0x3F00) { continue; }             // bits the size would use
		if (wgpuWorld::textureSlotSpansBlocks((first >> 16) & 0x07FF)) { greedySpanned++; continue; }

		int x = faces[i * 4 + 1] - chunkX * CHUNK_SIZE;
		int z = faces[i * 4 + 3] - chunkZ * CHUNK_SIZE;
		int y = third & 0xFF;
		if (level == 1)
		{
			// halfDetailY: 2y - 1, so a half-detail row is 2 blocks from
			// the next, but the lowest (0) is 1 from the one above it.
			if ((x & 1) || (z & 1) || y == 0) { continue; }
			x /= 2; z /= 2; y = (y + 1) / 2;
		}
		const int s = level == 0 ? CHUNK_SIZE : CHUNK_SIZE / 2;
		const int h = level == 0 ? CHUNK_HEIGHT : CHUNK_HEIGHT / 2;
		if (x < 0 || z < 0 || x >= s || z >= s || y >= h) { continue; }

		int n = 0, u = 0, v = 0;
		if (side == 0 || side == 1) { n = z; u = x; v = y; }
		else if (side == 2 || side == 3) { n = y; u = x; v = z; }
		else { n = x; u = z; v = y; }
		const Dims d = dimsOf(level, side);
		const int cell = regionStart(level, side) + (n * d.u + u) * d.v + v;
		if (grid[cell] != -1) { continue; }           // two faces in one place: leave both
		grid[cell] = i;
		cells.push_back(cell);
		placed[i] = 1;
	}

	std::sort(cells.begin(), cells.end());
	greedyCubeFaces += cells.size();
	out.clear();
	out.reserve(faces.size());

	for (int cell : cells)
	{
		const int start = grid[cell];
		if (start < 0) { continue; }

		int level = 0, side = 0, local = 0;
		if (cell < 6 * fullCells) { side = cell / fullCells; local = cell % fullCells; }
		else { level = 1; side = (cell - 6 * fullCells) / halfCells; local = (cell - 6 * fullCells) % halfCells; }
		const Dims d = dimsOf(level, side);
		const int v = local % d.v;
		const int u = (local / d.v) % d.u;

		const int key0 = faces[start * 4];
		const int key2 = faces[start * 4 + 2] & ~0xFF;
		auto matches = [&](int at)
		{
			const int f = grid[at];
			return f >= 0 && faces[f * 4] == key0 && (faces[f * 4 + 2] & ~0xFF) == key2;
		};

		int height = 1;
		while (v + height < d.v && height < maxV && matches(cell + height)) { height++; }
		int width = 1;
		while (u + width < d.u && width < maxU)
		{
			const int row = cell + width * d.v;
			bool all = true;
			for (int k = 0; k < height && all; k++) { all = matches(row + k); }
			if (!all) { break; }
			width++;
		}
		for (int a = 0; a < width; a++)
			for (int b = 0; b < height; b++) { grid[cell + a * d.v + b] = -1; }

		const int size = (width - 1) | ((height - 1) << 4);
		out.push_back(faces[start * 4] | (((size >> 6) & 7) << 13));
		out.push_back(faces[start * 4 + 1]);
		out.push_back(faces[start * 4 + 2] | ((size & 0x3F) << 8));
		out.push_back(faces[start * 4 + 3]);
	}

	for (int i = 0; i < count; i++)
	{
		if (placed[i]) { continue; }
		out.insert(out.end(), faces.begin() + i * 4, faces.begin() + i * 4 + 4);
	}
	greedyFacesIn += count;
	greedyFacesOut += out.size() / 4;
	faces.swap(out);
}

void pushFaceShapeTextureAndColor(std::vector<int> &vect, short shape, short texture, unsigned short color)
{

	// texture and color format
	// obxxxxx000'00000000
	//  color    texture

	//permaAssertComment(texture < 1000, "Too many textures");
	if (texture > 1000) { texture = 0; }

	unsigned short textureAndColor = texture;
	color <<= 11;

	textureAndColor |= color;

	vect.push_back(mergeShortsUnsigned(shape, textureAndColor));


}


void pushFlagsLightAndPosition(std::vector<int> &vect,
	glm::ivec3 position,
	bool isWater, bool isInWater,
	unsigned char sunLight, unsigned char torchLight, unsigned char aoShape)
{

	//0x    FF      FF      FF    FF
	//   -flags----light----position--

	unsigned char light = merge4bits(sunLight, torchLight);

	unsigned char flags = 0;
	if (isWater)
	{
		flags |= 0b1;
	}

	if (isInWater)
	{
		flags |= 0b10;
	}

	//aoShape &= 0x0F;
	aoShape <<= 4;
	flags |= aoShape;

	//shadow flag stuff.


	unsigned short firstHalf = mergeChars(flags, light);
	//unsigned short firstHalf = mergeChars(flags, 0xFF);

	int positionY = mergeShorts((short)position.y, firstHalf);

	vect.push_back(position.x);
	vect.push_back(positionY);
	vect.push_back(position.z);
};


inline uint32_t hash(int x, int y, int z)
{
	uint32_t h = static_cast<uint32_t>(x) * 374761393 +
		static_cast<uint32_t>(y) * 668265263 +
		static_cast<uint32_t>(z) * 2147483647;
	h ^= (h >> 13);
	h *= 1274126177;
	h ^= (h >> 16);
	return h;
}

bool getRandomChance(int x, int y, int z, float chance)
{
	std::minstd_rand rng;
	rng.seed(hash(x,y,z));

	return getRandomChance(rng, chance);
}


bool Chunk::bake(Chunk *left, Chunk *right, Chunk *front, Chunk *back, 
	Chunk *frontLeft, Chunk *frontRight, Chunk *backLeft, Chunk *backRight,
	glm::ivec3 playerPosition,
	std::vector<TransparentCandidate> &transparentCandidates,
	std::vector<int> &opaqueGeometry,
	std::vector<int> &transparentGeometry,
	std::vector<glm::ivec4> &lights, int lod, Renderer &renderer
	)
{

	bool updateGeometry = 0;
	bool updateTransparency = 0;

	bakeAndDontSendDataToOpenGl(left, right, front, back, frontLeft, frontRight, backLeft,
		backRight, playerPosition, transparentCandidates, opaqueGeometry,
		transparentGeometry, lights, updateGeometry, updateTransparency, lod, renderer);

	//send data to GPU
	sendDataToOpenGL(updateGeometry, updateTransparency, transparentCandidates,
		opaqueGeometry, transparentGeometry, lights);

	if ((updateTransparency && transparentElementCountSize > 0) || updateGeometry)
	{
		return true;
	}
	else
	{
		return false;
	}

}



bool Chunk::bakeAndDontSendDataToOpenGl(Chunk *left,
	Chunk *right, Chunk *front,
	Chunk *back, Chunk *frontLeft, 
	Chunk *frontRight, Chunk *backLeft, Chunk *backRight, 
	glm::ivec3 playerPosition, std::vector<TransparentCandidate> &transparentCandidates, 
	std::vector<int> &opaqueGeometry, std::vector<int> &transparentGeometry, 
	std::vector<glm::ivec4> &lights,
	bool &updateGeometry,
	bool &updateTransparency, int lod, Renderer &renderer)
{

	updateGeometry = 0;
	updateTransparency = isDirtyTransparency();

	if (
		isDirty()
		|| (!isNeighbourToLeft() && left != nullptr)
		|| (!isNeighbourToRight() && right != nullptr)
		|| (!isNeighbourToFront() && front != nullptr)
		|| (!isNeighbourToBack() && back != nullptr)

		|| (!isNeighbourToFrontLeft() && frontLeft != nullptr)
		|| (!isNeighbourToFrontRight() && frontRight != nullptr)
		|| (!isNeighbourToBackLeft() && backLeft != nullptr)
		|| (!isNeighbourToBackRight() && backRight != nullptr)
		|| currentLod != lod
		)
	{
		updateGeometry = true;
		updateTransparency = true;
	}

	opaqueGeometry.clear();
	transparentGeometry.clear();
	transparentCandidates.clear();
	lights.clear();

	currentLod = lod;

	// O2: read once, so the faces marked to stay apart below (keepApartBit)
	// are always cleared by mergeFaces.
	const bool greedyThisBake = greedyMeshingActive();

#pragma region helpers

	const int FRONT = 0;
	const int BACK = 1;
	const int TOP = 2;
	const int BOTTOM = 3;
	const int LEFT = 4;
	const int RIGHT = 5;

	const int DOWN_FRONT = 6;
	const int DOWN_BACK = 7;
	const int DOWN_LEFT = 8;
	const int DOWN_RIGHT = 9;

	const int UP_FRONT = 10;
	const int UP_BACK = 11;
	const int UP_LEFT = 12;
	const int UP_RIGHT = 13;

	const int UP_FRONTLEFT = 14;
	const int UP_FRONTRIGHT = 15;
	const int UP_BACKLEFT = 16;
	const int UP_BACKRIGHT = 17;

	const int DOWN_FRONTLEFT = 18;
	const int DOWN_FRONTRIGHT = 19;
	const int DOWN_BACKLEFT = 20;
	const int DOWN_BACKRIGHT = 21;

	const int FRONTLEFT = 22;
	const int FRONTRIGHT = 23;
	const int BACKLEFT = 24;
	const int BACKRIGHT = 25;

	auto getGpuIdIndexForBlockWithVariation = [&](BlockType type, int i,
		int x, int y, int z) -> std::uint16_t
	{

		if (type == bricks || type == bricks_wall || type == bricks_slabs || type == bricks_stairs)
		{
			if (getRandomChance(x, y, z, 0.2))
			{
				return BRICKS_VARIATION_TEXTURE_INDEX * 4;
			}
		}
		else if (type == blueBricks ||
			type == blueBricks_wall || type == blueBricks_slabs || type == blueBricks_stairs
			)
		{
			if (getRandomChance(x, y, z, 0.2))
			{
				return BLUE_BRICKS_VARIATION_TEXTURE_INDEX * 4;
			}
		}

		return getGpuIdIndexForBlock(type, i);
	};

	auto justGetBlock = [&](int x, int y, int z) -> Block *
	{
		int HEIGHT = CHUNK_HEIGHT;
		int SIZE = CHUNK_SIZE;
		if (lod == 1) { HEIGHT = CHUNK_HEIGHT / 2; }
		if (lod == 1) { SIZE = CHUNK_SIZE / 2; }

		if (y >= HEIGHT || y < 0) { return nullptr; }

		if (x >= 0 && x < SIZE && z >= 0 && z < SIZE)
		{
			return &unsafeGet(x, y, z, lod);
		}

		if (x >= 0 && x < SIZE)
		{
			//z is the problem
			if (z < 0)
			{
				if (back)
				{
					return &back->unsafeGet(x, y, SIZE - 1, lod);
				}
			}
			else
			{
				if (front)
				{
					return &front->unsafeGet(x, y, 0, lod);
				}
			}
		}
		else if (z >= 0 && z < SIZE)
		{
			//x is the problem
			if (x < 0)
			{
				if (left)
				{
					return &left->unsafeGet(SIZE - 1, y, z, lod);
				}
			}
			else
			{
				if (right)
				{
					return &right->unsafeGet(0, y, z, lod);
				}
			}
		}
		else
		{
			//both are the problem
			if (x < 0 && z < 0)
			{
				if (backLeft)
				{
					return &backLeft->unsafeGet(SIZE - 1, y, SIZE - 1, lod);
				}
			}
			else
				if (x >= SIZE && z < 0)
				{
					if (backRight)
					{
						return &backRight->unsafeGet(0, y, SIZE - 1, lod);
					}
				}
				else if (x < 0 && z >= SIZE)
				{
					if (frontLeft)
					{
						return &frontLeft->unsafeGet(SIZE - 1, y, 0, lod);
					}
				}
				else
					if (x >= SIZE && z >= SIZE)
					{
						if (frontRight)
						{
							return &frontRight->unsafeGet(0, y, 0, lod);
						}
					}
					else
					{
						permaAssertComment(0, "error in chunk get neighbour logic!");
					}

			return nullptr;
		}

		return nullptr;
	};

	auto getNeighboursLogic = [&](int x, int y, int z, Block *sides[26], int lod)
	{

		auto bfront = justGetBlock(x, y, z + 1);
		auto bback = justGetBlock(x, y, z - 1);
		auto btop = justGetBlock(x, y + 1, z);
		auto bbottom = justGetBlock(x, y - 1, z);
		auto bleft = justGetBlock(x - 1, y, z);
		auto bright = justGetBlock(x + 1, y, z);

		auto bdownfront = justGetBlock(x, y - 1, z + 1);
		auto bdownback = justGetBlock(x, y - 1, z - 1);
		auto bdownleft = justGetBlock(x - 1, y - 1, z);
		auto bdownright = justGetBlock(x + 1, y - 1, z);

		auto bupfront = justGetBlock(x, y + 1, z + 1);
		auto bupback = justGetBlock(x, y + 1, z - 1);
		auto bupleft = justGetBlock(x - 1, y + 1, z);
		auto bupright = justGetBlock(x + 1, y + 1, z);

		auto bupfrontLeft = justGetBlock(x - 1, y + 1, z + 1);
		auto bupfrontright = justGetBlock(x + 1, y + 1, z + 1);
		auto bupbackleft = justGetBlock(x - 1, y + 1, z - 1);
		auto bupbackright = justGetBlock(x + 1, y + 1, z - 1);

		sides[0] = bfront;
		sides[1] = bback;
		sides[2] = btop;
		sides[3] = bbottom;
		sides[4] = bleft;
		sides[5] = bright;

		sides[6] = bdownfront;
		sides[7] = bdownback;
		sides[8] = bdownleft;
		sides[9] = bdownright;

		sides[10] = bupfront;
		sides[11] = bupback;
		sides[12] = bupleft;
		sides[13] = bupright;

		sides[14] = bupfrontLeft;
		sides[15] = bupfrontright;
		sides[16] = bupbackleft;
		sides[17] = bupbackright;

		sides[18] = justGetBlock(x - 1, y - 1, z + 1);
		sides[19] = justGetBlock(x + 1, y - 1, z + 1);
		sides[20] = justGetBlock(x - 1, y - 1, z - 1);
		sides[21] = justGetBlock(x + 1, y - 1, z - 1);

		sides[22] = justGetBlock(x - 1, y, z + 1);
		sides[23] = justGetBlock(x + 1, y, z + 1);
		sides[24] = justGetBlock(x - 1, y, z - 1);
		sides[25] = justGetBlock(x + 1, y, z - 1);

	};

	auto determineAOShape = [&](int i, Block *sides[26])
	{
		int aoShape = 0;

		auto calculateSide = [](Block *sides[26], bool front,
			bool back, bool left, bool right,
			bool frontLeft, bool frontRight, bool backLeft, bool backRight)
		{

			int aoShape = 0;

			if (frontLeft)
			{
				aoShape = 6;
			}
			else if (frontRight)
			{
				aoShape = 7;
			}
			else if (backLeft)
			{
				aoShape = 8;
			}
			else if (backRight)
			{
				aoShape = 5;
			}


			if (front || (frontRight && frontLeft))
			{
				aoShape = 1;
			}
			else if (back || (backRight && backLeft))
			{
				aoShape = 2;
			}
			else if (left || (backLeft && frontLeft))
			{
				aoShape = 3;
			}
			else if (right || (backRight && frontRight))
			{
				aoShape = 4;
			}


			//opposite corners
			if ((frontLeft && backRight)
				|| (frontRight && backLeft))
			{
				aoShape = 14;
			}


			//darker corners
			if ((front && (left || backLeft)) ||
				(backLeft && frontLeft && frontRight) || (left && frontRight))
			{
				aoShape = 10;
			}
			else if (front && (right || backRight) ||
				(frontLeft && frontRight && backRight) || (right && frontLeft)
				)
			{
				aoShape = 11;
			}
			else if (back && (left || frontLeft) ||
				(frontLeft && backLeft && backRight) || (left && backRight)

				)
			{
				aoShape = 12;
			}
			else if (back && (right || frontRight) ||
				(backLeft && backRight && frontRight) || (right && backLeft)
				)
			{
				aoShape = 9;
			}

			bool backLeftCorner = back || backLeft || left;
			bool backRightCorner = back || backRight || right;
			bool frontLeftCorner = front || frontLeft || left;
			bool frontRightCorner = front || frontRight || right;

			if (backLeftCorner && backRightCorner && frontLeftCorner && frontRightCorner)
			{
				aoShape = 13; //full shaodw
			}

			return aoShape;
		};

		if (i == 0) // front
		{
			bool upFront = (sides[UP_FRONT] && sides[UP_FRONT]->isOpaque());
			bool downFront = (sides[DOWN_FRONT] && sides[DOWN_FRONT]->isOpaque());
			bool leftFront = (sides[FRONTLEFT] && sides[FRONTLEFT]->isOpaque());
			bool rightFront = (sides[FRONTRIGHT] && sides[FRONTRIGHT]->isOpaque());

			bool upFrontLeft = (sides[UP_FRONTLEFT] && sides[UP_FRONTLEFT]->isOpaque());
			bool upFrontRight = (sides[UP_FRONTRIGHT] && sides[UP_FRONTRIGHT]->isOpaque());
			bool downFrontLeft = (sides[DOWN_FRONTLEFT] && sides[DOWN_FRONTLEFT]->isOpaque());
			bool downFrontRight = (sides[DOWN_FRONTRIGHT] && sides[DOWN_FRONTRIGHT]->isOpaque());

			aoShape = calculateSide(sides,
				leftFront, rightFront, upFront, downFront,
				upFrontLeft, downFrontLeft, upFrontRight,
				downFrontRight);
		}
		else if (i == 1) // back
		{
			bool upBack = (sides[UP_BACK] && sides[UP_BACK]->isOpaque());
			bool downBack = (sides[DOWN_BACK] && sides[DOWN_BACK]->isOpaque());
			bool leftBack = (sides[BACKLEFT] && sides[BACKLEFT]->isOpaque());
			bool rightBack = (sides[BACKRIGHT] && sides[BACKRIGHT]->isOpaque());

			bool upBackLeft = (sides[UP_BACKLEFT] && sides[UP_BACKLEFT]->isOpaque());
			bool upBackRight = (sides[UP_BACKRIGHT] && sides[UP_BACKRIGHT]->isOpaque());
			bool downBackLeft = (sides[DOWN_BACKLEFT] && sides[DOWN_BACKLEFT]->isOpaque());
			bool downBackRight = (sides[DOWN_BACKRIGHT] && sides[DOWN_BACKRIGHT]->isOpaque());

			aoShape = calculateSide(sides,
				leftBack, rightBack, upBack, downBack,
				upBackLeft, downBackLeft, upBackRight,
				downBackRight);
		}
		else
			if (i == 2) //top
			{
				bool upFront = (sides[UP_FRONT] && sides[UP_FRONT]->isOpaque());
				bool upBack = (sides[UP_BACK] && sides[UP_BACK]->isOpaque());
				bool upLeft = (sides[UP_LEFT] && sides[UP_LEFT]->isOpaque());
				bool upRight = (sides[UP_RIGHT] && sides[UP_RIGHT]->isOpaque());

				bool upFrontLeft = (sides[UP_FRONTLEFT] && sides[UP_FRONTLEFT]->isOpaque());
				bool upFrontRight = (sides[UP_FRONTRIGHT] && sides[UP_FRONTRIGHT]->isOpaque());
				bool upBackLeft = (sides[UP_BACKLEFT] && sides[UP_BACKLEFT]->isOpaque());
				bool upBackRight = (sides[UP_BACKRIGHT] && sides[UP_BACKRIGHT]->isOpaque());

				aoShape = calculateSide(sides, upFront, upBack, upLeft, upRight, upFrontLeft, upFrontRight,
					upBackLeft, upBackRight);
			}
			else
				if (i == 3) //bottom
				{
					bool downFront = (sides[DOWN_FRONT] && sides[DOWN_FRONT]->isOpaque());
					bool downBack = (sides[DOWN_BACK] && sides[DOWN_BACK]->isOpaque());
					bool downLeft = (sides[DOWN_LEFT] && sides[DOWN_LEFT]->isOpaque());
					bool downRight = (sides[DOWN_RIGHT] && sides[DOWN_RIGHT]->isOpaque());

					bool downFrontLeft = (sides[DOWN_FRONTLEFT] && sides[DOWN_FRONTLEFT]->isOpaque());
					bool downFrontRight = (sides[DOWN_FRONTRIGHT] && sides[DOWN_FRONTRIGHT]->isOpaque());
					bool downBackLeft = (sides[DOWN_BACKLEFT] && sides[DOWN_BACKLEFT]->isOpaque());
					bool downBackRight = (sides[DOWN_BACKRIGHT] && sides[DOWN_BACKRIGHT]->isOpaque());

					aoShape = calculateSide(sides,
						downLeft, downRight, downFront, downBack,
						downFrontLeft, downBackLeft, downFrontRight, downBackRight
					);
				}
				else if (i == 4) //left
				{
					bool upLeft = (sides[UP_LEFT] && sides[UP_LEFT]->isOpaque());
					bool downLeft = (sides[DOWN_LEFT] && sides[DOWN_LEFT]->isOpaque());
					bool leftFront = (sides[FRONTLEFT] && sides[FRONTLEFT]->isOpaque());
					bool leftBack = (sides[BACKLEFT] && sides[BACKLEFT]->isOpaque());

					bool upFrontLeft = (sides[UP_FRONTLEFT] && sides[UP_FRONTLEFT]->isOpaque());
					bool upBackLeft = (sides[UP_BACKLEFT] && sides[UP_BACKLEFT]->isOpaque());
					bool downFrontLeft = (sides[DOWN_FRONTLEFT] && sides[DOWN_FRONTLEFT]->isOpaque());
					bool downBackLeft = (sides[DOWN_BACKLEFT] && sides[DOWN_BACKLEFT]->isOpaque());

					aoShape = calculateSide(sides,
						leftBack, leftFront, upLeft, downLeft,
						upBackLeft, downBackLeft, upFrontLeft, downFrontLeft
					);

				}
				else if (i == 5) //right
				{
					bool upRight = (sides[UP_RIGHT] && sides[UP_RIGHT]->isOpaque());
					bool downRight = (sides[DOWN_RIGHT] && sides[DOWN_RIGHT]->isOpaque());
					bool rightFront = (sides[FRONTRIGHT] && sides[FRONTRIGHT]->isOpaque());
					bool rightBack = (sides[BACKRIGHT] && sides[BACKRIGHT]->isOpaque());

					bool upFrontRight = (sides[UP_FRONTRIGHT] && sides[UP_FRONTRIGHT]->isOpaque());
					bool upBackRight = (sides[UP_BACKRIGHT] && sides[UP_BACKRIGHT]->isOpaque());
					bool downFrontRight = (sides[DOWN_FRONTRIGHT] && sides[DOWN_FRONTRIGHT]->isOpaque());
					bool downBackRight = (sides[DOWN_BACKRIGHT] && sides[DOWN_BACKRIGHT]->isOpaque());

					aoShape = calculateSide(sides,
						rightFront, rightBack, upRight, downRight,
						upFrontRight, downFrontRight, upBackRight, downBackRight
					);

				}

		return aoShape;
	};

	auto blockBakeLogicForSolidBlocks = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b, bool isAnimated)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 0);

		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y, z + this->data.z * CHUNK_SIZE};
		auto type = b.getType();
		auto color = b.getColor();

		for (int i = 0; i < 6; i++)
		{

			if (
				(!(isAnyLeaves(b.getType()) && sides[i] != nullptr && isAnyLeaves((sides[i])->getType()))
				&&
				(sides[i] != nullptr && !(sides[i])->isOpaque()))
				||
				(
				//(i == 3 && y == 0) ||		//display the bottom face
				(i == 2 && y == CHUNK_HEIGHT - 1) //display the top face
				)
				)
			{

				pushFaceShapeTextureAndColor(*currentVector, i + isAnimated * 10,
					getGpuIdIndexForBlockWithVariation(type, i, x, y, z), color);


				int aoShape = determineAOShape(i, sides);
				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;

				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				if (dontUpdateLightSystem)
				{
					sunLight = 15;
					torchLight = 0;
				}
				else if (isLightEmitor(b.getType()))
				{
					if (sides[i]) { sunLight = sides[i]->getSkyLight(); }
					torchLight = 15;
				}
				else if (i == 2 && y == CHUNK_HEIGHT - 1)
				{
					sunLight = 15; //top face;

				}
				else if (y == 0 && i == 3)
				{
					sunLight = 10; //bottom face;

				}
				else  if (sides[i] != nullptr)
				{
					sunLight = sides[i]->getSkyLight();
					torchLight = sides[i]->getLight();
				}
				///
				if (isTransparentGeometry(b.getType()))
				{
					sunLight = std::max(sunLight, b.getSkyLight());
					torchLight = std::max(torchLight, b.getLight());
				}

				pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
					sunLight, torchLight, aoShape);
				// A leaf block's face: bit 14 of the position's y (0-255, so
				// free; chunkFaces.wgsl's leafFlag), so its sides catch the
				// sun as a canopy's do (sunFacing).
				if (isAnyLeaves(b.getType())) { (*currentVector)[currentVector->size() - 2] |= (1 << 14); }

				// Ground that grass blades stand on (Renderer's
				// findGrassCells): flag bit 3 on the top of a grass block
				// open to the air, or of anything under tall grass, where a
				// tuft stands; that also sets bit 15 of the position's y
				// (0-255, so free). chunkFaces.wgsl's bladeGround dithers it
				// darker under the blades.
				if (i == TOP && sides[TOP])
				{
					const auto above = sides[TOP]->getType();
					const auto type = b.getType();
					const bool tuft = above == BlockTypes::grass;
					if (tuft || (sides[TOP]->air()
						&& (type == BlockTypes::grassBlock || type == BlockTypes::yellowGrass)))
					{
						(*currentVector)[currentVector->size() - 2] |= (1 << 27) | (tuft ? (1 << 15) : 0);
						// A top in thick tall grass (on 3 or more of the eight
						// blocks round it, a level up): bit 14 (the leaf bit,
						// never on a grass top; chunkFaces.wgsl's
						// tuftNearFlag). The tufts' blades lean over it and
						// shade it; its turf among the far cards is shaded
						// as they would (grass.wgsl's turfAmongCards). Beside
						// one or two tufts it matched the blades as it was.
						{
							static const int over[8] = {UP_FRONT, UP_BACK, UP_LEFT, UP_RIGHT,
								UP_FRONTLEFT, UP_FRONTRIGHT, UP_BACKLEFT, UP_BACKRIGHT};
							int tufts = 0;
							for (int n : over)
							{
								if (sides[n] && sides[n]->getType() == BlockTypes::grass) { tufts++; }
							}
							if (tufts >= 3) { (*currentVector)[currentVector->size() - 2] |= (1 << 14); }
						}
					}
				}

				// O2: a top that may have a grass decal laid on it
				// (blockBakeLogicForDecals: a grass block beside it, sides or
				// corners) stays one face a block. The decal is drawn at the
				// same depth as the top under it, which a merged face would
				// reach by a slightly different sum, and the two would flicker.
				// More tops than get a decal, which only costs some merging.
				if (greedyThisBake && i == TOP && !isAnimated && b.canHaveDecals() && type != BlockTypes::grassBlock)
				{
					const int around[8] = {FRONT, BACK, LEFT, RIGHT, FRONTLEFT, FRONTRIGHT, BACKLEFT, BACKRIGHT};
					for (int k : around)
					{
						if (sides[k] && sides[k]->getType() == BlockTypes::grassBlock)
						{
							(*currentVector)[currentVector->size() - 2] |= keepApartBit;
							break;
						}
					}
				}

			}
		}
	};

	//todo reuse up
	auto calculateLightThings = [&](unsigned char &sunLight, unsigned char &torchLight,
		Block *side, Block &b, int i, int y)
	{
		sunLight = 0;
		torchLight = 0;
		if (dontUpdateLightSystem)
		{
			sunLight = 15;
			torchLight = 0;
		}
		else if (isLightEmitor(b.getType()))
		{
			if (side) { sunLight = side->getSkyLight(); }
			torchLight = 15;
		}
		else if (i == 2 && y == CHUNK_HEIGHT - 1)
		{
			sunLight = 15; //top face;

		}
		else if (y == 0 && i == 3)
		{
			sunLight = 10; //bottom face;

		}
		else  if (side != nullptr)
		{
			sunLight = side->getSkyLight();
			torchLight = side->getLight();
		}
		///
		if (isTransparentGeometry(b.getType()))
		{
			sunLight = std::max(sunLight, b.getSkyLight());
			torchLight = std::max(torchLight, b.getLight());
		}
	};

	// A half-detail block spans 2y-0.5 to 2y+1.5 from its position (the LOD1
	// corner rows in renderer.cpp), and is solid if any of its 2x2x2 blocks
	// is, so at 2y its top is level with the true ground or a block above
	// it, and the step showed as a wall facing the player where half detail
	// begins. Drawn a block lower, it is level with the ground or a block
	// below it: never above, and a step down faces away from the player,
	// who is always on the full-detail side. The world's bottom stays put
	// (positions are 0-255).
	auto halfDetailY = [&](int y) { return std::max(y * 2 - 1, 0); };

	// Roadmap P3: air that no light reaches, in every one of its 2x2x2
	// blocks (an empty half-detail block keeps their brightest light): a
	// cave's inside, which half detail is too far away to see into. It
	// hides the half-detail faces next to it as a solid block would; where
	// it meets lit air (a cave goes dark about fifteen blocks in) it gets a
	// face of its own instead (blockBakeLogicForLodCaps), so a cave mouth
	// seen from afar is closed, as dark as the walls before it. On test2
	// most half-detail faces were these caves' walls. Water is never dark
	// air: the sea floor stays. OURCRAFT_LOD_DARK_AIR=0 turns it off, for
	// the before-and-after.
	static const bool darkAirOn = []()
	{
		const char *env = std::getenv("OURCRAFT_LOD_DARK_AIR");
		return env == nullptr || std::atoi(env) != 0;
	}();
	auto darkAir = [&](Block *b) -> bool
	{
		if (!darkAirOn || dontUpdateLightSystem || b == nullptr) { return false; }
		return b->getType() == BlockTypes::air && b->getSkyLight() == 0 && b->getLight() == 0;
	};

	// Half detail meets full detail at a chunk's edge: a half-detail block is
	// solid if any of its 2x2x2 blocks is, so it could stand higher
	// than the neighbour drawn at full detail, and its side face, hidden by
	// the neighbour's half-detail block, left a one-block opening there
	// that showed the sky (bug snapshot 2026-11-19_21-40-28). So a side face
	// at the edge is drawn when any of the four full-detail blocks behind it
	// is open, whatever detail the neighbour is drawn at (nothing needs
	// rebaking when the boundary moves; next to a half-detail neighbour the
	// face is inside that neighbour's block and hidden). Returns the open
	// block, the most sky-lit one, to light the face from; null if none.
	auto lodSeamOpening = [&](int x, int y, int z, int i) -> Block *
	{
		const int half = CHUNK_SIZE / 2;
		Chunk *next = nullptr;
		int nx = 0, nz = 0;   // the first of the two blocks behind the face, in `next`
		int ax = 0, az = 0;   // the step to the second
		if (i == FRONT && z == half - 1) { next = front; nx = x * 2; nz = 0; ax = 1; }
		else if (i == BACK && z == 0) { next = back; nx = x * 2; nz = CHUNK_SIZE - 1; ax = 1; }
		else if (i == RIGHT && x == half - 1) { next = right; nx = 0; nz = z * 2; az = 1; }
		else if (i == LEFT && x == 0) { next = left; nx = CHUNK_SIZE - 1; nz = z * 2; az = 1; }
		if (!next) { return nullptr; }
		// The two full-detail rows the face covers, as drawn (halfDetailY).
		const int bottom = halfDetailY(y);
		Block *open = nullptr;
		for (int k = 0; k < 2; k++)
			for (int dy = 0; dy < 2; dy++)
			{
				const int ny = bottom + dy;
				if (ny >= CHUNK_HEIGHT) { continue; }
				Block &n = next->unsafeGet(nx + ax * k, ny, nz + az * k);
				if (n.isOpaque() || darkAir(&n)) { continue; }
				if (!open || n.getSkyLight() > open->getSkyLight()) { open = &n; }
			}
		return open;
	};

	auto blockBakeLogicForLods = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 1);

		glm::ivec3 position = {(x * 2) + this->data.x * CHUNK_SIZE, halfDetailY(y), (z * 2) + this->data.z * CHUNK_SIZE};

		for (int i = 0; i < 6; i++)
		{
			Block *seam = (sides[i] != nullptr && (sides[i]->isOpaque() || darkAir(sides[i])))
				? lodSeamOpening(x, y, z, i) : nullptr;

			if (
				(!(isAnyLeaves(b.getType()) && sides[i] != nullptr && isAnyLeaves((sides[i])->getType()))
				&&
				(sides[i] != nullptr && !(sides[i])->isOpaque() && !darkAir(sides[i])))
				||
				(
				//(i == 3 && y == 0) ||		//display the bottom face
				(i == 2 && y == CHUNK_HEIGHT/2 - 1) //display the top face
				)
				|| seam
				)
			{
				// The face at a seam takes its light from the open block.
				if (seam) { sides[i] = seam; }

				auto type = b.getType();
				currentVector->push_back(mergeShorts(i + lod1Parts,
					getGpuIdIndexForBlock(type, i)));

				int aoShape = determineAOShape(i, sides);
				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;

				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				calculateLightThings(sunLight, torchLight, sides[i], b, i, y);

				//todo idea instead of is whater type flag why not just look for the texture id maybe?
				pushFlagsLightAndPosition(*currentVector, position, type == BlockTypes::water, isInWater,
					sunLight, torchLight, aoShape);
				// A leaf block's face, as full detail marks it.
				if (isAnyLeaves(type)) { (*currentVector)[currentVector->size() - 2] |= (1 << 14); }

				// A grass top: the ground the near grass is tinted on
				// (chunkFaces.wgsl's grassGroundTint), so half detail meets
				// full detail in the same colour. Under tufts when at least
				// two of its four columns have one, in the two rows over its
				// top (where its highest blocks' tufts stand).
				if (i == TOP && sides[TOP] && !sides[TOP]->isOpaque()
					&& (type == BlockTypes::grassBlock || type == BlockTypes::yellowGrass))
				{
					int tufts = 0;
					for (int cx = 0; cx < 2; cx++)
						for (int cz = 0; cz < 2; cz++)
						{
							for (int dy = 1; dy <= 2; dy++)
							{
								const int ty = y * 2 + dy;
								if (ty >= CHUNK_HEIGHT) { break; }
								if (unsafeGet(x * 2 + cx, ty, z * 2 + cz).getType() == BlockTypes::grass) { tufts++; break; }
							}
						}
					(*currentVector)[currentVector->size() - 2] |= (1 << 27) | (tufts >= 2 ? (1 << 15) : 0);
				}

			}
		}
	};

	// Roadmap P3: dark air's faces toward lit air (darkAir), where a cave
	// goes dark. In the commonest solid around it (stone if none), lit by
	// the open block in front, as any face is.
	auto blockBakeLogicForLodCaps = [&](int x, int y, int z, std::vector<int> *currentVector)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 1);

		BlockType wall = BlockTypes::stone;
		{
			BlockType types[6] = {}; int counts[6] = {}; int n = 0, most = 0;
			for (int i = 0; i < 6; i++)
			{
				if (!sides[i] || !sides[i]->isOpaque()) { continue; }
				const BlockType t = sides[i]->getType();
				int k = 0;
				for (; k < n; k++) { if (types[k] == t) { counts[k]++; break; } }
				if (k == n) { types[n] = t; counts[n] = 1; n++; }
				if (counts[k] > most) { most = counts[k]; wall = t; }
			}
		}

		glm::ivec3 position = {(x * 2) + this->data.x * CHUNK_SIZE, halfDetailY(y), (z * 2) + this->data.z * CHUNK_SIZE};
		for (int i = 0; i < 6; i++)
		{
			Block *open = sides[i];
			if (open == nullptr || open->isOpaque() || darkAir(open)) { continue; }
			currentVector->push_back(mergeShorts(i + lod1Parts, getGpuIdIndexForBlock(wall, i)));
			const bool isInWater = open->getType() == BlockTypes::water;
			pushFlagsLightAndPosition(*currentVector, position, false, isInWater,
				open->getSkyLight(), open->getLight(), 0);
		}
	};

	auto blockBakeLogicForStairs = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 0);

		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y, z + this->data.z * CHUNK_SIZE};

		int rotation = b.getRotationFor365RotationTypeBlocks();
		auto color = b.getColor();

		for (int i = 0; i < 6; i++)
		{

			if (
				(sides[i] != nullptr && !(sides[i])->isOpaque())
				|| (
				//(i == 3 && y == 0) ||		//display the bottom face
				(i == 2 && y == CHUNK_HEIGHT - 1) //display the top face
				)
				)
			{

				int aoShape = determineAOShape(i, sides);
				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;
				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				calculateLightThings(sunLight, torchLight, sides[i], b, i, y);


				auto placeFlagsLightsNormally = [&]()
				{
					pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
						sunLight, torchLight, aoShape);
				};

				auto placeNormally = [&]()
				{
					pushFaceShapeTextureAndColor(*currentVector, i,
						getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
					placeFlagsLightsNormally();
				};

				if (i == 0)
				{
					//front
					if (rotation == 2)
					{
						placeNormally();
					}
					else
					{
						//bottom rim
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 0,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();

						if (rotation == 1)
						{
							pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 4,
								getGpuIdIndexForBlockWithVariation(b.getType(), 1, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else
							if (rotation == 3)
							{
								pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 6,
									getGpuIdIndexForBlockWithVariation(b.getType(), 1, x, y, z), color);
								placeFlagsLightsNormally();
							}
					}

				}
				else if (i == 1)
				{
					//back
					if (rotation == 0)
					{
						placeNormally();
					}
					else
					{
						//bottom rim
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 1,
							getGpuIdIndexForBlockWithVariation(b.getType(), 1, x, y, z), color);
						placeFlagsLightsNormally();

						if (rotation == 1)
						{
							pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 5,
								getGpuIdIndexForBlockWithVariation(b.getType(), 1, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else
							if (rotation == 3)
							{
								pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 7,
									getGpuIdIndexForBlockWithVariation(b.getType(), 1, x, y, z), color);
								placeFlagsLightsNormally();
							}
					}

				}
				else if (i == 2)
				{
					//top

				}
				else if (i == 3)
				{
					//bottom
					placeNormally();
				}
				else if (i == 4)
				{
					//left
					if (rotation == 1)
					{
						placeNormally();
					}
					else
					{
						//bottom rim
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 2,
							getGpuIdIndexForBlockWithVariation(b.getType(), 2, x, y, z), color);
						placeFlagsLightsNormally();

						if (rotation == 0)
						{
							pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 0,
								getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else if (rotation == 2)
						{
							pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 2,
								getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
							placeFlagsLightsNormally();
						}
					}


				}
				else if (i == 5)
				{
					//right
					if (rotation == 3)
					{
						placeNormally();
					}
					else
					{
						//bottom rim
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 3,
							getGpuIdIndexForBlockWithVariation(b.getType(), 3, x, y, z), color);
						placeFlagsLightsNormally();

						if (rotation == 0)
						{
							pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 1,
								getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else
							if (rotation == 2)
							{
								pushFaceShapeTextureAndColor(*currentVector, cornerUpStartGeometry + 3,
									getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
								placeFlagsLightsNormally();
							}

					}

				}



			}
		}


		//top face
		if (sides[2] != nullptr && !(sides[2])->isOpaque()
			|| y == CHUNK_HEIGHT - 1
			)
		{

			int aoShape = determineAOShape(2, sides);
			bool isInWater = (sides[2] != nullptr) && sides[2]->getType() == BlockTypes::water;
			unsigned char sunLight = 0;
			unsigned char torchLight = 0;
			calculateLightThings(sunLight, torchLight, sides[2], b, 2, y);

			auto placeFlagsLightsNormally = [&]()
			{
				pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
					sunLight, torchLight, aoShape);
			};

			if (rotation == 0)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 0,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 2)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 1,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 1)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 2,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 3)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 3,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
		}

		//middle faces
		if (
			(y == CHUNK_HEIGHT - 1) ||
			(sides[0] != nullptr && !(sides[0])->isOpaque()) ||
			(sides[1] != nullptr && !(sides[1])->isOpaque()) ||
			(sides[2] != nullptr && !(sides[2])->isOpaque()) ||
			(sides[4] != nullptr && !(sides[4])->isOpaque()) ||
			(sides[5] != nullptr && !(sides[5])->isOpaque())
			)
		{
			int aoShape = determineAOShape(2, sides);
			//bool isInWater = (sides[2] != nullptr) && sides[2]->getType() == BlockTypes::water;
			bool isInWater = 0;
			unsigned char sunLight = 0;
			unsigned char torchLight = 0;
			calculateLightThings(sunLight, torchLight, sides[2], b, 2, y);

			auto placeFlagsLightsNormally = [&]()
			{
				pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
					sunLight, torchLight, aoShape);
			};

			if (rotation == 0)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfBottomPartStartGeometry + 1,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();


				pushFaceShapeTextureAndColor(*currentVector, frontalMiddleTopPieceStartGeometry + 0,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 2)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfBottomPartStartGeometry + 0,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();


				pushFaceShapeTextureAndColor(*currentVector, frontalMiddleTopPieceStartGeometry + 1,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 1)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfBottomPartStartGeometry + 3,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();


				pushFaceShapeTextureAndColor(*currentVector, frontalMiddleTopPieceStartGeometry + 2,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 3)
			{
				pushFaceShapeTextureAndColor(*currentVector, topHalfBottomPartStartGeometry + 2,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();


				pushFaceShapeTextureAndColor(*currentVector, frontalMiddleTopPieceStartGeometry + 3,
					getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
				placeFlagsLightsNormally();
			}


		}


	};

	auto blockBakeLogicForWalls = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		int sideFace = 0;

		if (b.getType() == logWall)
		{
			sideFace = 2;
		}

		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 0);

		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y, z + this->data.z * CHUNK_SIZE};

		int rotation = b.getRotationFor365RotationTypeBlocks();
		auto color = b.getColor();

		for (int i = 0; i < 6; i++)
		{

			if (
				(sides[i] != nullptr && !(sides[i])->isOpaque())
				|| (
				//(i == 3 && y == 0) ||		//display the bottom face
				(i == 2 && y == CHUNK_HEIGHT - 1) //display the top face
				)
				)
			{

				int aoShape = determineAOShape(i, sides);
				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;
				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				calculateLightThings(sunLight, torchLight, sides[i], b, i, y);

				auto placeFlagsLightsNormally = [&]()
				{
					pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
						sunLight, torchLight, aoShape);
				};

				auto placeNormally = [&]()
				{
					pushFaceShapeTextureAndColor(*currentVector, i,
						getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
					placeFlagsLightsNormally();
				};

				if (i == 0)
				{
					//front
					if (rotation == 2)
					{
						placeNormally();
					}
					else
					{
						if (rotation == 1)
						{

							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 0,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else if (rotation == 3)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 1,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
					}

				}
				else if (i == 1)
				{
					//back
					if (rotation == 0)
					{
						placeNormally();
					}
					else
					{
						if (rotation == 1)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 2,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else if (rotation == 3)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 3,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
					}

				}
				else if (i == 2)
				{
					if (rotation == 0)
					{
						pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 0,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (rotation == 2)
					{
						pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 1,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (rotation == 1)
					{
						pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 2,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (rotation == 3)
					{
						pushFaceShapeTextureAndColor(*currentVector, topHalfStartGeometry + 3,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}

				}
				else if (i == 3)
				{
					if (rotation == 0)
					{
						pushFaceShapeTextureAndColor(*currentVector, wallsBottomPart + 0,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (rotation == 2)
					{
						pushFaceShapeTextureAndColor(*currentVector, wallsBottomPart + 1,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (rotation == 1)
					{
						pushFaceShapeTextureAndColor(*currentVector, wallsBottomPart + 2,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (rotation == 3)
					{
						pushFaceShapeTextureAndColor(*currentVector, wallsBottomPart + 3,
							getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
						placeFlagsLightsNormally();
					}
				}
				else if (i == 4)
				{
					//left
					if (rotation == 1)
					{
						placeNormally();
					}
					else
					{
						if (rotation == 0)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 4,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else if (rotation == 2)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 5,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
					}


				}
				else if (i == 5)
				{
					//right
					if (rotation == 3)
					{
						placeNormally();
					}
					else
					{
						if (rotation == 0)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 6,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
						else if (rotation == 2)
						{
							pushFaceShapeTextureAndColor(*currentVector, wallsSideParts + 7,
								getGpuIdIndexForBlockWithVariation(b.getType(), sideFace, x, y, z), color);
							placeFlagsLightsNormally();
						}
					}

				}

			}

		}


		//inner face
		if (
			(sides[0] != nullptr && !sides[0]->isOpaque()) ||
			(sides[1] != nullptr && !sides[1]->isOpaque()) ||
			(sides[2] != nullptr && !sides[2]->isOpaque()) ||
			(sides[3] != nullptr && !sides[3]->isOpaque()) ||
			(sides[4] != nullptr && !sides[4]->isOpaque()) ||
			(sides[5] != nullptr && !sides[5]->isOpaque()) ||
			y == CHUNK_HEIGHT - 1 ||
			y == 0
			)
		{

			int aoShape = 0;
			bool isInWater = 0;
			unsigned char sunLight = b.getSkyLight();
			unsigned char torchLight = b.getLight();

			if (dontUpdateLightSystem)
			{
				sunLight = 15;
				torchLight = 0;
			}

			//calculateLightThings(sunLight, torchLight, sides[i], b, i, y);

			auto placeFlagsLightsNormally = [&]()
			{
				pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
					sunLight, torchLight, aoShape);
			};


			if (rotation == 0)
			{


				int i = 0; //front
				aoShape = determineAOShape(i, sides);

				pushFaceShapeTextureAndColor(*currentVector, wallsInnerFace,
					getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 1)
			{
				int i = 5; //right
				aoShape = determineAOShape(i, sides);
				pushFaceShapeTextureAndColor(*currentVector, wallsInnerFace + 3,
					getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 2)
			{
				int i = 1; //back
				aoShape = determineAOShape(i, sides);
				pushFaceShapeTextureAndColor(*currentVector, wallsInnerFace + 1,
					getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
				placeFlagsLightsNormally();
			}
			else if (rotation == 3)
			{
				int i = 4; //left
				aoShape = determineAOShape(i, sides);
				pushFaceShapeTextureAndColor(*currentVector, wallsInnerFace + 2,
					getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
				placeFlagsLightsNormally();
			}


		}

	};

	auto blockBakeLogicForSlabs = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 0);


		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y, z + this->data.z * CHUNK_SIZE};
		auto color = b.getColor();

		if (b.getTopPartForSlabs())
		{
			for (int i = 0; i < 6; i++)
			{


				int aoShape = determineAOShape(i, sides);
				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;
				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				calculateLightThings(sunLight, torchLight, sides[i], b, i, y);


				auto placeFlagsLightsNormally = [&]()
				{
					pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
						sunLight, torchLight, aoShape);
				};

				auto placeNormally = [&]()
				{
					pushFaceShapeTextureAndColor(*currentVector, i,
						getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
					placeFlagsLightsNormally();
				};

				if (
					(sides[i] != nullptr && !(sides[i])->isOpaque())
					|| (
					//(i == 3 && y == 0) ||		//display the bottom face
					(i == 2 && y == CHUNK_HEIGHT - 1) //display the top face
					)
					)
				{

					//bottom face
					if (i == 3)
					{
						//bottom face
					}
					else if (i == 2)
					{
						placeNormally();

					}
					else if (i == 0)
					{
						pushFaceShapeTextureAndColor(*currentVector, slabTopSides + 0,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (i == 1)
					{
						pushFaceShapeTextureAndColor(*currentVector, slabTopSides + 1,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (i == 4)
					{
						pushFaceShapeTextureAndColor(*currentVector, slabTopSides + 2,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (i == 5)
					{
						pushFaceShapeTextureAndColor(*currentVector, slabTopSides + 3,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}


				}


			}

			//bottom face (in this case in the middle)
			if (
				(y == CHUNK_HEIGHT - 1) ||
				(sides[0] != nullptr && !(sides[0])->isOpaque()) ||
				(sides[1] != nullptr && !(sides[1])->isOpaque()) ||
				(sides[3] != nullptr && !(sides[3])->isOpaque()) ||
				(sides[4] != nullptr && !(sides[4])->isOpaque()) ||
				(sides[5] != nullptr && !(sides[5])->isOpaque())
				)
			{
				int aoShape = determineAOShape(2, sides);
				//bool isInWater = (sides[2] != nullptr) && sides[2]->getType() == BlockTypes::water;
				bool isInWater = 0;
				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				//calculateLightThings(sunLight, torchLight, sides[2], b, 2, y);

				if (dontUpdateLightSystem)
				{
					sunLight = 15;
					torchLight = 0;
				}
				else
				{
					sunLight = b.getSkyLight();
					torchLight = b.getLight();
				}

				pushFaceShapeTextureAndColor(*currentVector, slabFaceUnderside,
					getGpuIdIndexForBlockWithVariation(b.getType(), 2, x, y, z), color);
				pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
					sunLight, torchLight, aoShape);
			}
		}
		else
		{
			for (int i = 0; i < 6; i++)
			{


				int aoShape = determineAOShape(i, sides);
				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;
				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				calculateLightThings(sunLight, torchLight, sides[i], b, i, y);


				auto placeFlagsLightsNormally = [&]()
				{
					pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
						sunLight, torchLight, aoShape);
				};

				auto placeNormally = [&]()
				{
					pushFaceShapeTextureAndColor(*currentVector, i,
						getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);
					placeFlagsLightsNormally();
				};

				if (
					(sides[i] != nullptr && !(sides[i])->isOpaque())
					|| (
					//(i == 3 && y == 0) ||		//display the bottom face
					(i == 2 && y == CHUNK_HEIGHT - 1) //display the top face
					)
					)
				{

					//bottom face
					if (i == 3)
					{
						placeNormally();
					}
					else if (i == 2)
					{
						//top face

					}
					else if (i == 0)
					{
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 0,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (i == 1)
					{
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 1,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (i == 4)
					{
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 2,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}
					else if (i == 5)
					{
						pushFaceShapeTextureAndColor(*currentVector, halfBottomStartGeometry + 3,
							getGpuIdIndexForBlockWithVariation(b.getType(), 0, x, y, z), color);
						placeFlagsLightsNormally();
					}


				}


			}

			//top face (in this case in the middle)
			if (
				(y == CHUNK_HEIGHT - 1) ||
				(sides[0] != nullptr && !(sides[0])->isOpaque()) ||
				(sides[1] != nullptr && !(sides[1])->isOpaque()) ||
				(sides[2] != nullptr && !(sides[2])->isOpaque()) ||
				(sides[4] != nullptr && !(sides[4])->isOpaque()) ||
				(sides[5] != nullptr && !(sides[5])->isOpaque())
				)
			{
				int aoShape = determineAOShape(2, sides);

				if ((sides[2] != nullptr) && (sides[2]->isOpaque()))
				{
					aoShape = 13; //full shadow
				}

				//bool isInWater = (sides[2] != nullptr) && sides[2]->getType() == BlockTypes::water;
				bool isInWater = 0;
				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				//calculateLightThings(sunLight, torchLight, sides[2], b, 2, y);

				if (dontUpdateLightSystem)
				{
					sunLight = 15;
					torchLight = 0;
				}
				else
				{
					sunLight = b.getSkyLight();
					torchLight = b.getLight();
				}

				pushFaceShapeTextureAndColor(*currentVector, slabTopFace,
					getGpuIdIndexForBlockWithVariation(b.getType(), 2, x, y, z), color);
				pushFlagsLightAndPosition(*currentVector, position, 0, isInWater,
					sunLight, torchLight, aoShape);
			}
		}



	};

	auto blockBakeLogicForDecals = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b
		)
	{

		const int grassSide = 142;
		const int grassCorner = 143;
		const int grassCornerBig = 144;
		const int grassFull = 145;
		const int grass3Sides = 146;
		Block *sides[26] = {};

		auto renderOneDecal = [&](int texture, int rotation)
		{
			
			unsigned char sunLight = 0;
			unsigned char torchLight = 0;
			int i = 2; //top face
			//calculateLightThings(sunLight, torchLight, sides[2], b, 2, y);

			if (dontUpdateLightSystem)
			{
				sunLight = 15;
				torchLight = 0;
			}
			else if (sides[2])
			{
				// The decal lies on the block's top, so it takes the light
				// above it, as the top face does: the block itself is opaque
				// and holds none.
				sunLight = sides[2]->getSkyLight();
				torchLight = sides[2]->getLight();
			}
			else if (y == CHUNK_HEIGHT - 1)
			{
				sunLight = 15;
			}

			pushFaceShapeTextureAndColor(transparentGeometry, decalsGeometry + rotation,
				texture * 4, b.getColor());

			int aoShape = determineAOShape(i, sides);

			bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;


			glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y,
					z + this->data.z * CHUNK_SIZE};
			pushFlagsLightAndPosition(transparentGeometry, position, 0, isInWater,
				sunLight, torchLight, aoShape);
		};

		if (b.canHaveDecals() && (y == CHUNK_HEIGHT - 1
			|| !unsafeGet(x, y + 1, z, 0).isOpaque()
			))
		{
			if (b.getType() == BlockTypes::grassBlock) { return; }

			getNeighboursLogic(x, y, z, sides, 0);

			bool frontDecal = 0;
			bool backDecal = 0;
			bool leftDecal = 0;
			bool rightDecal = 0;

			bool frontLeftDecal = 0;
			bool frontRightDecal = 0;
			bool backLeftDecal = 0;
			bool backRightDecal = 0;

			if (sides[FRONT] && sides[FRONT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_FRONT] || !sides[UP_FRONT]->isOpaque())) { frontDecal = true; }
			if (sides[BACK] && sides[BACK]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_BACK] || !sides[UP_BACK]->isOpaque())) { backDecal = true; }
			if (sides[LEFT] && sides[LEFT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_LEFT] || !sides[UP_LEFT]->isOpaque())) { leftDecal = true; }
			if (sides[RIGHT] && sides[RIGHT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_RIGHT] || !sides[UP_RIGHT]->isOpaque())) { rightDecal = true; }

			if (frontDecal && rightDecal && backDecal && leftDecal)
			{
				renderOneDecal(grassFull, 0);
				return;
			}

			if (sides[FRONTLEFT] && sides[FRONTLEFT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_FRONTLEFT] || !sides[UP_FRONTLEFT]->isOpaque())) { frontLeftDecal = true; }
			if (sides[BACKLEFT] && sides[BACKLEFT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_BACKLEFT] || !sides[UP_BACKLEFT]->isOpaque())) { backLeftDecal = true; }
			if (sides[FRONTRIGHT] && sides[FRONTRIGHT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_FRONTRIGHT] || !sides[UP_FRONTRIGHT]->isOpaque())) { frontRightDecal = true; }
			if (sides[BACKRIGHT] && sides[BACKRIGHT]->getType() == BlockTypes::grassBlock
				&& (!sides[UP_BACKRIGHT] || !sides[UP_BACKRIGHT]->isOpaque())) { backRightDecal = true; }


			bool didCorner = false;
			if (frontDecal && rightDecal)
			{
				//corner big
				renderOneDecal(grassCornerBig, 0);
				didCorner = true;
			}else if (backDecal && rightDecal)
			{
				renderOneDecal(grassCornerBig, 1);
				didCorner = true;
			}else if (backDecal && leftDecal)
			{
				renderOneDecal(grassCornerBig, 2);
				didCorner = true;
			}
			else if (frontDecal && leftDecal)
			{
				renderOneDecal(grassCornerBig, 3);
				didCorner = true;

			}

			if (!didCorner)
			{
				if (frontDecal) { renderOneDecal(grassSide, 0); }
				if (rightDecal) { renderOneDecal(grassSide, 1); }
				if (backDecal) { renderOneDecal(grassSide, 2); }
				if (leftDecal) { renderOneDecal(grassSide, 3); }
			}
			
			//small corners
			if (!frontDecal && !rightDecal && frontRightDecal) { renderOneDecal(grassCorner, 0); }
			if (!backDecal && !rightDecal && backRightDecal) { renderOneDecal(grassCorner, 1); }
			if (!backDecal && !leftDecal && backLeftDecal) { renderOneDecal(grassCorner, 2); }
			if (!frontDecal && !leftDecal && frontLeftDecal) { renderOneDecal(grassCorner, 3); }



		}


	};

	auto blockBakeLogicForTransparentBlocks = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b, int lod
		)
	{
		int chunkPosX = data.x * CHUNK_SIZE;
		int chunkPosZ = data.z * CHUNK_SIZE;

		glm::vec3 displace[6] = {{0,0,0.5f},{0,0,-0.5f},{0,0.5f,0},{0,-0.5f,0},{-0.5f,0,0},{0.5f,0,0},};

		std::array<glm::vec2, 6> distances = {};
		for (int i = 0; i < 6; i++)
		{
			glm::ivec3 blockPos = glm::ivec3{x, y, z};
			if (lod == 1) { blockPos *= 2; }

			auto diff = glm::vec3(playerPosition - blockPos - glm::ivec3{chunkPosX, 0, chunkPosZ}) - displace[i];
			distances[i].x = glm::dot(diff, diff);
			distances[i].y = i;
		}

		std::sort(distances.begin(), distances.end(), [](glm::vec2 &a,
			glm::vec2 &b)
		{
			return a.x > b.x;
		});

		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, lod);

		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y,
				z + this->data.z * CHUNK_SIZE};

		if (lod == 1)
		{
			position = glm::vec3{x * 2 + this->data.x * CHUNK_SIZE, halfDetailY(y),
				z * 2 + this->data.z * CHUNK_SIZE};
		}

		const bool blockIsWater = b.getType() == BlockTypes::water;
		// Water with nothing over it: its surface.
		const bool waterSurface = blockIsWater && !(sides[TOP] && sides[TOP]->getType() == BlockTypes::water);

		// Water's surface, corner by corner (as Minecraft draws it): each
		// corner the average of the water's heights in the four blocks
		// around it, so flowing water slopes evenly from block to block
		// instead of standing in flat steps. Heights within the block: 0.92 a
		// source's (or falling water's), 0.11 less a level; sources weigh
		// ten times as much (a pool stays flat where a stream leaves it). An
		// opening of air counts as nothing there, so the water dips over the
		// edge it pours from; water over a block beside it raises the corner
		// to the block's top, to meet the fall. Solid blocks don't count.
		// 4 bits a corner (corner cx + 2 cz): 0-14 half levels below a
		// source's surface, 15 the block's top. Only on surfaces (water with
		// nothing over it), at full detail.
		int waterCorners = 0;
		float waterCornerDrop[4] = {};
		if (waterSurface && lod == 0)
		{
			const int sideX[2] = {LEFT, RIGHT};
			const int upX[2] = {UP_LEFT, UP_RIGHT};
			const int sideZ[2] = {BACK, FRONT};
			const int upZ[2] = {UP_BACK, UP_FRONT};
			const int diagonal[2][2] = {{BACKLEFT, BACKRIGHT}, {FRONTLEFT, FRONTRIGHT}};
			const int upDiagonal[2][2] = {{UP_BACKLEFT, UP_BACKRIGHT}, {UP_FRONTLEFT, UP_FRONTRIGHT}};
			const float sourceHeight = 0.92f;
			const float levelDrop = 0.11f; // chunkFaces.wgsl's waterLevelDrop

			for (int cz = 0; cz < 2; cz++)
				for (int cx = 0; cx < 2; cx++)
				{
					float total = 0;
					float weight = 0;
					bool full = false;
					auto add = [&](Block *n, Block *above)
					{
						if (!n) { return; }
						if (n->getType() == BlockTypes::water)
						{
							if (above && above->getType() == BlockTypes::water) { full = true; return; }
							const bool still = n->getWaterFalling() || n->getWaterLevel() == 0;
							const float h = sourceHeight - (n->getWaterFalling() ? 0 : n->getWaterLevel()) * levelDrop;
							const float w = still ? 10.f : 1.f;
							total += h * w;
							weight += w;
						}
						else if (n->air())
						{
							weight += 1;
						}
					};

					Block *alongX = sides[sideX[cx]];
					Block *alongZ = sides[sideZ[cz]];
					add(&b, nullptr);
					add(alongX, sides[upX[cx]]);
					add(alongZ, sides[upZ[cz]]);
					// The diagonal only past water: not round a solid block's corner.
					if ((alongX && alongX->getType() == BlockTypes::water) || (alongZ && alongZ->getType() == BlockTypes::water))
					{
						add(sides[diagonal[cz][cx]], sides[upDiagonal[cz][cx]]);
					}

					const int k = cx + cz * 2;
					int code = 15;
					float drop = -0.08f;
					if (!full)
					{
						const float halfLevels = (sourceHeight - total / weight) / (levelDrop * 0.5f);
						code = std::clamp((int)std::lround(halfLevels), 0, 14);
						drop = code * levelDrop * 0.5f;
					}
					waterCorners |= code << (k * 4);
					waterCornerDrop[k] = drop;
				}
		}

		// Which way the water runs over this block's surface, for the
		// shader's waves (chunkFaces.wgsl's waterFlowWaves): down its slope.
		// In the bits a painted block keeps its colour in (water has none):
		// 0 still, 1-8 one of eight directions (the signs of x and z), and
		// on water's sides 9, falling.
		int waterFlow = 0;
		if (waterCorners)
		{
			// Downhill: toward the corners that drop more.
			const float runX = ((waterCornerDrop[1] + waterCornerDrop[3]) - (waterCornerDrop[0] + waterCornerDrop[2])) * 0.5f;
			const float runZ = ((waterCornerDrop[2] + waterCornerDrop[3]) - (waterCornerDrop[0] + waterCornerDrop[1])) * 0.5f;
			const float length = std::sqrt(runX * runX + runZ * runZ);
			if (length > 0.03f)
			{
				// Within 22.5 degrees of an axis, along it.
				const float lean = 0.383f * length;
				const int sx = runX > lean ? 1 : runX < -lean ? -1 : 0;
				const int sz = runZ > lean ? 1 : runZ < -lean ? -1 : 0;
				// 1-8: (sx + 1) + (sz + 1) * 3, less the middle.
				const int cell = (sx + 1) + (sz + 1) * 3;
				waterFlow = cell < 4 ? cell + 1 : cell;
			}
		}

		// Water falls down a side open to the air when it is falling itself
		// (water over it), or the opening has nothing under it to stand on:
		// it pours over that edge. The leading edge of water spreading
		// over the ground is not falling.
		auto waterFallsBeside = [&](int i)
		{
			if (lod != 0) { return false; }
			if (!waterSurface || b.getWaterFalling()) { return true; }
			int downSide = i == FRONT ? DOWN_FRONT : i == BACK ? DOWN_BACK : i == LEFT ? DOWN_LEFT : DOWN_RIGHT;
			Block *under = sides[downSide];
			return under && !under->isColidable();
		};

		// The corners ride above the water's orientation (22-35 at full
		// detail, under 128 at any), which the shader reads from the low 7
		// bits of a water face's shape: shape bits 7-15 hold the corners'
		// low 9 bits, the flag byte's bits 2-7 (unused on water) the next 6,
		// and the colour's top bit (the flow code needs only 4) the last.
		auto waterShapeBits = [&]() { return (waterCorners & 0x1FF) << 7; };
		auto waterColorBits = [&](int flow) { return flow | (((waterCorners >> 15) & 1) << 4); };

		for (int index = 0; index < 6; index++)
		{
			int i = distances[index].y;
			auto color = b.getColor();

			bool isWater = blockIsWater;

			if ((sides[i] != nullptr
				&& (!(sides[i])->isOpaque() && sides[i]->getType() != b.getType())
				) ||
				(
				isWater && i == 2 //display water if there is a block on top
				)
				|| (
				//(i == 3 && y == 0) ||		//display the bottom face
				(i == 2 && y == CHUNK_HEIGHT - 1)
				)
				)
			{

				//no faces in between water (neighbouring surfaces share their
				//corners, waterCorners, so they meet)
				if (isWater && sides[i] && sides[i]->getType() == BlockTypes::water) { continue; }

				//no faces in between same types
				if (sides[i] && sides[i]->getType() == b.getType()) { continue; }


				unsigned char sunLight = 0;
				unsigned char torchLight = 0;
				calculateLightThings(sunLight, torchLight, sides[i], b, i, y);


				if (isWater)
				{
					//front back top bottom left right
					if (i == 0 || i == 1 || i == 4 || i == 5)
					{
						int currentIndex = i;

						//bootom variant
						bool bottomVariant = 0;

						auto doABottomCheck = [&](int checkDown)
						{
							if (sides[BOTTOM])
							{
								auto blockBottom = *sides[BOTTOM];
								if (blockBottom.getType() == BlockTypes::water)
								{
									if (sides[checkDown]
										&& (sides[checkDown]->getType() == BlockTypes::water)
										)
									{
										bottomVariant = true;
									}
								}
							}
						};

						if (i == FRONT)
						{
							doABottomCheck(DOWN_FRONT);
						}
						else if (i == BACK)
						{
							doABottomCheck(DOWN_BACK);
						}
						else if (i == LEFT)
						{
							doABottomCheck(DOWN_LEFT);
						}
						else if (i == RIGHT)
						{
							doABottomCheck(DOWN_RIGHT);
						}

						bool topVariant = 1;
						if (y < CHUNK_HEIGHT - 1)
						{
							auto blockTop = unsafeGet(x, y + 1, z);
							if (blockTop.getType() != BlockTypes::water)
							{
								currentIndex += 22;
								topVariant = false;
							}
						}

						if (topVariant && !bottomVariant)
						{
							currentIndex = i; //normal block
						}
						else if (topVariant && bottomVariant)
						{
							if (i == 0) { currentIndex = 32; } //front
							if (i == 1) { currentIndex = 33; } //back
							if (i == 4) { currentIndex = 34; } //front
							if (i == 5) { currentIndex = 35; } //front
						}
						else if (!topVariant && !bottomVariant)
						{
							//normal water
							currentIndex = i + 22;
						}
						else if (!topVariant && bottomVariant)
						{
							//bottom water;
							if (i == 0) { currentIndex = 28; } //front
							if (i == 1) { currentIndex = 29; } //back
							if (i == 4) { currentIndex = 30; } //front
							if (i == 5) { currentIndex = 31; } //front
						}

						if (lod == 1) { currentIndex = i + lod1Parts; }
						else { currentIndex |= waterShapeBits(); }

						pushFaceShapeTextureAndColor(*currentVector, currentIndex,
							getGpuIdIndexForBlock(b.getType(), i),
							waterColorBits(waterFallsBeside(i) ? 9 : 0));

					}
					else
					{
						int currentIndex = i + 22;

						if (lod == 1) { currentIndex = i + lod1Parts; }
						else { currentIndex |= waterShapeBits(); }

						pushFaceShapeTextureAndColor(*currentVector, currentIndex,
							getGpuIdIndexForBlock(b.getType(), i), waterColorBits(i == TOP ? waterFlow : 0));
					}

					//if (!sides[2] || sides[2]->type != BlockTypes::water)
					//{
					//	currentVector->push_back(mergeShorts(i + 22, getGpuIdIndexForBlock(b.type, i)));
					//}

				}
				else
				{
					int currentIndex = i;
					if (lod == 1) { currentIndex = i + lod1Parts; }
					pushFaceShapeTextureAndColor(*currentVector, currentIndex,
						getGpuIdIndexForBlock(b.getType(), i), color);
				}

				// (Water's flag bits 2-7 carry its corners instead.)
				int aoShape = isWater ? 0 : determineAOShape(i, sides);

				bool isInWater = (sides[i] != nullptr) && sides[i]->getType() == BlockTypes::water;

				pushFlagsLightAndPosition(*currentVector, position, isWater, isInWater,
					sunLight, torchLight, aoShape);
				if (isWater) { (*currentVector)[currentVector->size() - 2] |= ((waterCorners >> 9) & 0x3F) << 26; }

				// Water's surface where it meets the land or a fall lands on
				// it: which of the eight blocks around it, at its own height,
				// are solid or have water over them, in bits
				// 8-15 of the position's y (0-255, so free; on other faces
				// bit 15 is the tuft's). chunkFaces.wgsl's shoreFoam draws
				// the foam along those sides and round those corners.
				// (At half detail too, from the half-detail blocks around:
				// roadmap P1. The shader spans the foam over the two blocks.)
				if (isWater && i == TOP)
				{
					static const int around[8] = {FRONT, BACK, LEFT, RIGHT,
						FRONTLEFT, FRONTRIGHT, BACKLEFT, BACKRIGHT};
					// The blocks over those: water there falls onto this
					// surface, and foams where it lands as at a shore.
					static const int over[8] = {UP_FRONT, UP_BACK, UP_LEFT, UP_RIGHT,
						UP_FRONTLEFT, UP_FRONTRIGHT, UP_BACKLEFT, UP_BACKRIGHT};
					// Running water (waterFlow 1-8) has no shore: its foam
					// streaks along the way it runs instead (chunkFaces.wgsl's
					// flowFoam). A fall landing on it still foams.
					const bool running = waterFlow != 0;
					int shore = 0;
					for (int n = 0; n < 8; n++)
					{
						Block *side = sides[around[n]];
						if (!running && side && side->getType() != BlockTypes::water && side->isColidable()) { shore |= 1 << n; }
						Block *above = sides[over[n]];
						if (above && above->getType() == BlockTypes::water) { shore |= 1 << n; }
					}
					(*currentVector)[currentVector->size() - 2] |= shore << 8;

					// Roadmap P1: a half-detail cell is two blocks tall, so its
					// water is drawn down to the cell under the lowest water
					// cell and up to the cell's top: a river a block deep
					// looked two deep, a darker blue than full detail's. How
					// much deeper it is drawn than it is, over its four
					// columns, in half blocks (0-3), in the flag bits 2-3 the
					// corners use at full detail (chunkFaces.wgsl's
					// halfDetailExcessShift: the water it crosses, less that).
					if (lod == 1)
					{
						auto isWaterAt = [&](int fx, int fy, int fz)
						{
							return fy >= 0 && fy < CHUNK_HEIGHT && unsafeGet(fx, fy, fz).getType() == BlockTypes::water;
						};
						int lowest = y;
						while (lowest > 0 && unsafeGet(x, lowest - 1, z, 1).getType() == BlockTypes::water) { lowest--; }
						const int drawnDepth = (2 * y + 2) - 2 * lowest;
						int excess = 0, columns = 0;
						for (int cx = 0; cx < 2; cx++)
							for (int cz = 0; cz < 2; cz++)
							{
								const int fx = x * 2 + cx, fz = z * 2 + cz;
								int top = -1;
								for (int fy = 2 * y + 1; fy >= 2 * y; fy--) { if (isWaterAt(fx, fy, fz)) { top = fy; break; } }
								if (top < 0) { continue; }
								int bed = top;
								while (bed > 0 && isWaterAt(fx, bed - 1, fz)) { bed--; }
								excess += drawnDepth - ((top + 1) - bed);
								columns++;
							}
						if (columns)
						{
							const int halves = std::clamp((int)std::lround(2.0 * excess / columns), 0, 3);
							(*currentVector)[currentVector->size() - 2] |= halves << 26;
						}
					}
				}

			}
		}
	};

	auto blockBakeLogicForGrassMesh = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 0);

		bool ocluded = 1;
		for (int i = 0; i < 6; i++)
		{
			if (sides[i] != nullptr && !sides[i]->isOpaque())
			{
				ocluded = 0;
				break;
			}
		}

		if (ocluded)return;

		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y,
			z + this->data.z * CHUNK_SIZE};

		auto color = b.getColor();
		bool snowGrass = 0;
		bool yellowGrass = 0;
		if (b.getType() == grass)
		{
			if (sides[BOTTOM] && sides[BOTTOM]->getType() == BlockTypes::snow_dirt)
			{
				snowGrass = true;
			}

			if (sides[BOTTOM] && sides[BOTTOM]->getType() == BlockTypes::yellowGrass)
			{
				yellowGrass = true;
			}
		}

		for (int i = 6; i <= 9; i++)
		{

			if (snowGrass)
			{
				pushFaceShapeTextureAndColor(*currentVector, i, SNOW_GRASS_TEXTURE_INDEX * 4, color);
				//currentVector->push_back(mergeShorts(i, SNOW_GRASS_TEXTURE_INDEX * 4));
			}
			else if (yellowGrass)
			{
				pushFaceShapeTextureAndColor(*currentVector, i, YELLOW_GRASS_TEXTURE_INDEX * 4, color);
			}
			else
			{
				pushFaceShapeTextureAndColor(*currentVector, i, getGpuIdIndexForBlock(b.getType(), 0), color);
			}

			if (dontUpdateLightSystem)
			{
				pushFlagsLightAndPosition(*currentVector, position, 0, 0, 15, 0, 0);
			}
			else
			{
				pushFlagsLightAndPosition(*currentVector, position,
					0, 0, b.getSkyLight(), b.getLight(), 0);
			}

			// A plain tall-grass plant: flag bit 2 (the flags byte is the
			// position y's top byte), so its sprite gives way to grass blades
			// near the camera (chunkFaces.wgsl's tallGrassFlag).
			if (b.getType() == BlockTypes::grass)
			{
				(*currentVector)[currentVector->size() - 2] |= (1 << 26);
			}

		}

	};

	// Tall grass far from the camera: grassBushFar.glb, the offset cards, with
	// the same pictures as the crossed sprite (its own, or snow or yellow
	// where it stands). Flag bit 2 still hands it to the near bush up close.
	auto blockBakeLogicForGrassBushFar = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		Block *sides[26] = {};
		getNeighboursLogic(x, y, z, sides, 0);

		bool ocluded = 1;
		for (int i = 0; i < 6; i++)
		{
			if (sides[i] != nullptr && !sides[i]->isOpaque())
			{
				ocluded = 0;
				break;
			}
		}
		if (ocluded) { return; }

		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y,
			z + this->data.z * CHUNK_SIZE};
		auto color = b.getColor();

		short texture = getGpuIdIndexForBlock(b.getType(), 0);
		if (sides[BOTTOM] && sides[BOTTOM]->getType() == BlockTypes::snow_dirt)
		{
			texture = SNOW_GRASS_TEXTURE_INDEX * 4;
		}
		else if (sides[BOTTOM] && sides[BOTTOM]->getType() == BlockTypes::yellowGrass)
		{
			texture = YELLOW_GRASS_TEXTURE_INDEX * 4;
		}

		// Thick tall grass (3 or more of the eight blocks round it): bit 14
		// (the leaf bit; chunkFaces.wgsl's tuftNearFlag on a tuft). Its far
		// cards, looked down on, are darkened as the tufts shade each other
		// (grass.wgsl's bladeCardColour); a lone tuft's blades are lit.
		bool thick = false;
		{
			static const int around[8] = {FRONT, BACK, LEFT, RIGHT, FRONTLEFT, FRONTRIGHT, BACKLEFT, BACKRIGHT};
			int tufts = 0;
			for (int n : around)
			{
				if (sides[n] && sides[n]->getType() == BlockTypes::grass) { tufts++; }
			}
			thick = tufts >= 3;
		}

		const Renderer::BlockGeometryIndex &geometry = renderer.blockGeometry[ModelsManager::grassBushFarModel];
		for (int i = 0; i < geometry.componentCount; i++)
		{
			pushFaceShapeTextureAndColor(*currentVector, (short)(i + geometry.startIndex), texture, color);
			if (dontUpdateLightSystem)
			{
				pushFlagsLightAndPosition(*currentVector, position, 0, 0, 15, 0, 0);
			}
			else
			{
				pushFlagsLightAndPosition(*currentVector, position,
					0, 0, b.getSkyLight(), b.getLight(), 0);
			}
			(*currentVector)[currentVector->size() - 2] |= (1 << 26) | (thick ? (1 << 14) : 0);
		}
	};

	auto blockBakeLogicForTorches = [&](int x, int y, int z,
		std::vector<int> *currentVector, Block &b)
	{
		glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y,
				z + this->data.z * CHUNK_SIZE};
		auto color = b.getColor();

		for (int i = 0; i < 6; i++)
		{

			if (i == 3)
			{
				auto bbottom = safeGet(x, y - 1, z);
				if (bbottom && bbottom->isOpaque()) { continue; }
			}

			pushFaceShapeTextureAndColor(*currentVector, i + 16,
				getGpuIdIndexForBlockWithVariation(b.getType(), i, x, y, z), color);

			if (dontUpdateLightSystem)
			{
				pushFlagsLightAndPosition(*currentVector, position, 0, 0, 15, 15, 0);
			}
			else
			{
				pushFlagsLightAndPosition(*currentVector, position,
					0, 0, b.getSkyLight(), b.getLight(), 0);
			}
		}

	};

#pragma endregion

	if (updateGeometry)
	{
		setDirty(0);
		setNeighbourToLeft(left != nullptr);
		setNeighbourToRight(right != nullptr);
		setNeighbourToFront(front != nullptr);
		setNeighbourToBack(back != nullptr);

		setNeighbourToFrontLeft(frontLeft != nullptr);
		setNeighbourToFrontRight(frontRight != nullptr);
		setNeighbourToBackLeft(backLeft != nullptr);
		setNeighbourToBackRight(backRight != nullptr);

		//update lod
		{
			memset(chunkLod1, 0, sizeof(chunkLod1));

			auto check = [&](Block &b)
			{
				if (!b.air() && !b.isGrassMesh()
					&& b.getType() != BlockTypes::torch
					&& b.getType() != BlockTypes::vines
					&& b.getType() != BlockTypes::ladder
					&& b.getType() != BlockTypes::lamp
					&& b.getType() != BlockTypes::torchWood
					&& b.getType() != BlockTypes::goblinTorch
					&& !b.isDecorativeFurniture()
					)
				{
					return true;
				}
				return false;
			};

			for (int x = 0; x < CHUNK_SIZE; x += 2)
				for (int z = 0; z < CHUNK_SIZE; z += 2)
					for (int y = 0; y < CHUNK_HEIGHT; y += 2)
					{

						//auto &b = unsafeGet(x, y, z);
						//auto &bFront = unsafeGet(x, y, z + 1);
						//auto &bRight = unsafeGet(x + 1, y, z);
						//auto &bFrontRight = unsafeGet(x + 1, y, z + 1);
						//auto &bTop = unsafeGet(x, y + 1, z);
						//auto &bTopFront = unsafeGet(x, y + 1, z + 1);
						//auto &bTopRight = unsafeGet(x + 1, y + 1, z);
						//auto &bTopFrontRight = unsafeGet(x + 1, y + 1, z + 1);

						Block b[8] = {};
						b[0] = unsafeGet(x, y + 1, z);
						b[1] = unsafeGet(x, y + 1, z + 1);
						b[2] = unsafeGet(x + 1, y + 1, z);
						b[3] = unsafeGet(x + 1, y + 1, z + 1);
						b[4] = unsafeGet(x, y, z);
						b[5] = unsafeGet(x, y, z + 1);
						b[6] = unsafeGet(x + 1, y, z);
						b[7] = unsafeGet(x + 1, y, z + 1);

						Block results[8] = {};
						int index = 0;

						for (int i = 0; i < 8; i++)
						{
							if (check(b[i]))
							{
								results[index].setType(fromAnyShapeToNormalBlockType(b[i].getType()));
								index++;
							}
						}

						Block finalResult = {};
						int counters[8] = {};

						for (int i = 0; i < index; i++)
						{
							if (results[i].getType() == 0) { break; }

							counters[i]++;

							for (int j = i + 1; j < index; j++)
							{
								if (results[j].getType() == 0) { break; }

								if (results[i].getType() == results[j].getType())
								{
									results[j].setType(0);
									counters[i]++;
								}
							}
						}

						int biggestIndex = 0;
						int biggestSize = 0;
						for (int i = 0; i < index; i++)
						{
							if (counters[i] == 0) { break; }

							if (counters[i] > biggestSize)
							{
								biggestSize = counters[i];
								biggestIndex = i;
							}
						}

						if (biggestSize)
						{
							finalResult.setType(results[biggestIndex].getType());
						}

						// A log anywhere in the eight wins, then a hay bale
						// (2026-11-25). By count, a trunk a block wide lost its
						// cells to the leaves round it and the ground under it:
						// caps floated over stumps, and a bale on the grass was
						// gone, so far trees and bales changed whenever their
						// chunk changed detail.
						{
							BlockType keep = 0;
							for (int i = 0; i < 8 && !keep; i++)
							{
								if (isAnyWoddenLOG(b[i].getType())) { keep = b[i].getType(); }
							}
							for (int i = 0; i < 8 && !keep; i++)
							{
								if (b[i].getType() == BlockTypes::hayBalde) { keep = b[i].getType(); }
							}
							if (keep) { finalResult.setType(fromAnyShapeToNormalBlockType(keep)); }
						}

						// Roadmap P1: water at the surface wins in at least two
						// of the four columns (water with air over it: not ice,
						// which floats on test2's lakes), or a stream a block
						// wide, which is two of eight blocks, became the sand
						// around it.
						{
							int surfaceColumns = 0;
							for (int cx = 0; cx < 2; cx++)
								for (int cz = 0; cz < 2; cz++)
									for (int dy = 1; dy >= 0; dy--)
									{
										Block &w = unsafeGet(x + cx, y + dy, z + cz);
										if (w.getType() != BlockTypes::water) { continue; }
										const int above = y + dy + 1;
										if (above < CHUNK_HEIGHT)
										{
											Block &a = unsafeGet(x + cx, above, z + cz);
											if (!a.air()) { break; }
										}
										surfaceColumns++;
										break;
									}
							if (surfaceColumns >= 2) { finalResult.setType(BlockTypes::water); }
						}

						if (finalResult.getType() && finalResult.isOpaque())
						{
							for (int i = 0; i < index; i++)
							{
								if (results[i].getLight() > finalResult.getLight())
								{
									finalResult.setLightLevel(results[i].getLight());
								}

								if (results[i].getSkyLight() > finalResult.getSkyLight())
								{
									finalResult.setSkyLevel(results[i].getSkyLight());
								}
							}
						}
						else if (finalResult.getType())
						{
							// Roadmap P1: water, leaves or glass, which the light
							// passes: their eight blocks' brightest light, as an
							// empty one keeps. (`results` hold the types alone, so
							// this was always none: the river bed under half-detail
							// water, lit from the water over it, was unlit, a dark
							// blue under the water's own.)
							for (int i = 0; i < 8; i++)
							{
								finalResult.setLightLevel(std::max(finalResult.getLight(), b[i].getLight()));
								finalResult.setSkyLevel(std::max(finalResult.getSkyLight(), b[i].getSkyLight()));
							}
						}
						else
						{
							// An empty half-detail block keeps its blocks' light: a face
							// takes its light from the block in front of it, and with
							// none every half-detail top was unlit, dark ground that
							// the fog turned blue past where half detail begins.
							for (int i = 0; i < 8; i++)
							{
								finalResult.setLightLevel(std::max(finalResult.getLight(), b[i].getLight()));
								finalResult.setSkyLevel(std::max(finalResult.getSkyLight(), b[i].getSkyLight()));
							}
						}

						chunkLod1[x / 2][z / 2][y / 2] = finalResult;
					}
		}

		auto bakeForBlockGeometry = [&](int x, int y, int z, Renderer::BlockGeometryIndex &geometry, Block &b)
		{


			//std::minstd_rand rng;
			//rng.seed(hash(x, y, z));
			//int rotation = getRandomNumber(rng, 0, 3);
			int rotation = 0;
			
			if (!b.noRotationForFurniture())
			{
				rotation = b.getRotationFor365RotationTypeBlocks();
			}


			auto type = b.getType();
			auto color = b.getColor();
			glm::ivec3 position = {x + this->data.x * CHUNK_SIZE, y, z + this->data.z * CHUNK_SIZE};
			for (int i = 0; i < geometry.componentCount; i++)
			{
				pushFaceShapeTextureAndColor(opaqueGeometry, i + geometry.startIndex + geometry.componentCount * rotation,
					getGpuIdIndexForBlockWithVariation(type, 0, x, y, z), color);

				if (dontUpdateLightSystem)
				{
					pushFlagsLightAndPosition(opaqueGeometry, position, 0, false,
						15, 0, 0);
				}
				else
				{
					pushFlagsLightAndPosition(opaqueGeometry, position, 0, false,
						b.getSkyLight(), b.getLight(), 0);
				}

			}

		};

		if (currentLod == 1)
		{


			for (int x = 0; x < CHUNK_SIZE/2; x ++)
				for (int z = 0; z < CHUNK_SIZE/2; z ++)
					for (int y = 0; y < CHUNK_HEIGHT / 2; y++)
					{
						auto &b = unsafeGet(x, y, z, 1);
						if (!b.air() && !b.isTransparentGeometry())
						{
							blockBakeLogicForLods(x, y, z, &opaqueGeometry, b);
						}
						else if (darkAir(&b))
						{
							blockBakeLogicForLodCaps(x, y, z, &opaqueGeometry);
						}
					}

		}
		else
		{
			for (int x = 0; x < CHUNK_SIZE; x++)
				for (int z = 0; z < CHUNK_SIZE; z++)
					for (int y = 0; y < CHUNK_HEIGHT; y++)
					{
						auto &b = unsafeGet(x, y, z);
						if (!b.air())
						{
							auto type = b.getType();

							if (b.isWallMesh())
							{
								blockBakeLogicForWalls(x, y, z, &opaqueGeometry, b);
							}
							else if (b.isStairsMesh())
							{
								blockBakeLogicForStairs(x, y, z, &opaqueGeometry, b);
							}
							else if (b.isSlabMesh())
							{
								blockBakeLogicForSlabs(x, y, z, &opaqueGeometry, b);
							}
							else
							if (b.getType() == BlockTypes::grass)
							{
								blockBakeLogicForGrassBushFar(x, y, z, &opaqueGeometry, b);
							}
							else if (b.isGrassMesh() || b.isCrossMesh())
							{
								blockBakeLogicForGrassMesh(x, y, z, &opaqueGeometry, b);
							}
							else if (b.getType() == BlockTypes::torch || b.getType() == BlockTypes::torchWood
								|| b.getType() == BlockTypes::goblinTorch
								)
							{
								if (!b.getRotatedOrStandingForWallOrStandingBlocks())
								{
									bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::torchModel], b);
								}
								else
								{
									bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::torchHolderModel], b);
								}
								
								//blockBakeLogicForTorches(x, y, z, &opaqueGeometry, b);
							}
							else if (b.getType() == BlockTypes::lamp)
							{
								if (!b.getRotatedOrStandingForWallOrStandingBlocks())
								{
									bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::lampModel], b);
								}
								else
								{
									bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::lampHolderModel], b);
								}

								//blockBakeLogicForTorches(x, y, z, &opaqueGeometry, b);
							}
							else if (b.getType() == BlockTypes::ladder)
							{
								bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::ladderModel], b);
							}
							else if (b.getType() == BlockTypes::vines)
							{
								bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::vinesModel], b);
							}
							else if (b.isFenceMesh())
							{

								bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::fence], b);



								auto bfront = justGetBlock(x, y, z + 1);
								auto bBack = justGetBlock(x, y, z - 1);
								auto bleft = justGetBlock(x - 1, y, z);
								auto bright = justGetBlock(x + 1, y, z);

								if (bfront && bfront->isFenceConnectorBlock()) { bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::fenceFront], b); }
								if (bBack && bBack->isFenceConnectorBlock()) { bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::fenceBack], b); }
								if (bleft && bleft->isFenceConnectorBlock()) { bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::fenceLeft], b); }
								if (bright && bright->isFenceConnectorBlock()) { bakeForBlockGeometry(x, y, z, renderer.blockGeometry[ModelsManager::fenceRight], b); }


							}
							else if (b.isDecorativeFurniture())
							{
								bakeForBlockGeometry(x, y, z, renderer.blockGeometry[getDefaultBlockShapeForFurniture(b.getType())], b);
							}
							else
							{
								if (!b.isTransparentGeometry())
								{
									blockBakeLogicForSolidBlocks(x, y, z, &opaqueGeometry, b, b.isAnimatedBlock());
								}
							}

							if (b.isLightEmitor())
							{
								lights.push_back({x + data.x * CHUNK_SIZE, y, z + data.z * CHUNK_SIZE,0});
							}
						}
					}
		}



		//todo see if removing this improves speed!!!!!1
		//trying to place the data in a better way for the gpu
		arangeData(opaqueGeometry);
		if (greedyThisBake) { mergeFaces(opaqueGeometry, data.x, data.z); }
	}

	if (updateTransparency)
	{
		setDirtyTransparency(0);

		int chunkPosX = data.x * CHUNK_SIZE;
		int chunkPosZ = data.z * CHUNK_SIZE;

		if (currentLod == 1)
		{
			for (int x = 0; x < CHUNK_SIZE/2; x++)
				for (int z = 0; z < CHUNK_SIZE/2; z++)
					for (int y = 0; y < CHUNK_HEIGHT/2; y++)
					{
						auto &b = unsafeGet(x, y, z, 1);

						//transparent geometry doesn't include air
						if (b.isTransparentGeometry())
						{
							glm::vec3 difference = playerPosition - glm::ivec3{x*2, y*2, z*2} - glm::ivec3{chunkPosX, 0, chunkPosZ};
							float distance = glm::dot(difference, difference);
							transparentCandidates.push_back({{x,y,z}, distance});
						}

					}

			std::sort(transparentCandidates.begin(), transparentCandidates.end(), [](TransparentCandidate &a,
				TransparentCandidate &b)
			{
				return a.distance > b.distance;
			});

			for (auto &c : transparentCandidates)
			{
				auto &b = unsafeGet(c.position.x, c.position.y, c.position.z, 1);
				blockBakeLogicForTransparentBlocks(c.position.x, c.position.y, c.position.z, &transparentGeometry,
					b, 1);
			}
		}
		else
		{
			for (int x = 0; x < CHUNK_SIZE; x++)
				for (int z = 0; z < CHUNK_SIZE; z++)
					for (int y = 0; y < CHUNK_HEIGHT; y++)
					{
						auto &b = unsafeGet(x, y, z);

						//transparent geometry doesn't include air
						if (b.isTransparentGeometry())
						{
							glm::vec3 difference = playerPosition - glm::ivec3{x, y, z} - glm::ivec3{chunkPosX, 0, chunkPosZ};
							float distance = glm::dot(difference, difference);
							transparentCandidates.push_back({{x,y,z}, distance});
						}
						else
						{
							blockBakeLogicForDecals(x, y, z, &transparentGeometry, b);
						}
						
					}

			std::sort(transparentCandidates.begin(), transparentCandidates.end(), [](TransparentCandidate &a,
				TransparentCandidate &b)
			{
				return a.distance > b.distance;
			});

			for (auto &c : transparentCandidates)
			{
				auto &b = unsafeGet(c.position.x, c.position.y, c.position.z);
				blockBakeLogicForTransparentBlocks(c.position.x, c.position.y, c.position.z, &transparentGeometry, 
					b, 0);
			}
		}


	};


	return updateTransparency || updateGeometry;
}

void Chunk::sendDataToOpenGL(bool updateGeometry,
	bool updateTransparency, std::vector<TransparentCandidate> &transparentCandidates,
	std::vector<int> &opaqueGeometry, std::vector<int> &transparentGeometry,
	std::vector<glm::ivec4> &lights)
{

	if (updateGeometry)
	{
		elementCountSize = opaqueGeometry.size() / 4; //todo magic number

		lightsElementCountSize = lights.size();
		geometryVersion++;

		wgpuWorld::setChunkFaces(this, opaqueGeometry);
		wgpuWorld::setChunkLights(this, lights);

	}

	if (updateTransparency)
	{
		transparentElementCountSize = transparentGeometry.size() / 4; //todo magic number

		wgpuWorld::setChunkTransparentFaces(this, transparentGeometry);
	}


}

bool Chunk::shouldBake(Chunk *left,
	Chunk *right, Chunk *front, Chunk *back,
	Chunk *frontLeft, Chunk *frontRight, Chunk *backLeft, Chunk *backRight, int lod)
{
	if (
		isDirty()
		|| isDirtyTransparency()
		|| (!isNeighbourToLeft() && left != nullptr)
		|| (!isNeighbourToRight() && right != nullptr)
		|| (!isNeighbourToFront() && front != nullptr)
		|| (!isNeighbourToBack() && back != nullptr)

		|| (!isNeighbourToFrontLeft() && frontLeft != nullptr)
		|| (!isNeighbourToFrontRight() && frontRight != nullptr)
		|| (!isNeighbourToBackLeft() && backLeft != nullptr)
		|| (!isNeighbourToBackRight() && backRight != nullptr)
		|| currentLod != lod
		)
	{
		return true;
	}

	return false;
}

bool Chunk::forShureShouldntbake(int lod)
{
	if(isDirty() || isDirtyTransparency() ||
		!isNeighbourToLeft() ||
		!isNeighbourToRight() ||
		!isNeighbourToFront() ||
		!isNeighbourToBack() ||
		!isNeighbourToFrontLeft() ||
		!isNeighbourToFrontRight() ||
		!isNeighbourToBackLeft() ||
		!isNeighbourToBackRight()
		|| currentLod != lod
		)
		
	{
		return false;
	}

	return true;
}

bool Chunk::shouldBakeOnlyBecauseOfTransparency(Chunk *left, Chunk *right, Chunk *front, Chunk *back)
{
	if (
		isDirty()
		|| (!isNeighbourToLeft() && left != nullptr)
		|| (!isNeighbourToRight() && right != nullptr)
		|| (!isNeighbourToFront() && front != nullptr)
		|| (!isNeighbourToBack() && back != nullptr)
		)
	{
		return false;
	}

	return isDirtyTransparency();
}


void Chunk::createGpuData()
{
	// Nothing to make: wgpuWorld keys a chunk's faces by the chunk itself
	// (setChunkFaces, setChunkTransparentFaces), on the first upload.
}

void Chunk::clearGpuData()
{
	wgpuWorld::removeChunk(this);
}

void Chunk::removeBlockDataFromThisPos(Block lastBlock,
	std::uint8_t x, std::uint8_t y, std::uint8_t z)
{

	auto type = lastBlock.getType();
	if (type == BlockTypes::structureBase)
	{
		blockData.baseBlocks.erase(fromBlockPosInChunkToHashValue(x, y, z));
	}

	if (isChest(type))
	{
		blockData.chestBlocks.erase(fromBlockPosInChunkToHashValue(x, y, z));
	}
		

}

std::vector<unsigned char> Chunk::getExtraDataForThisPosAndRemoveIt(Block lastBlock,
	std::uint8_t x, std::uint8_t y, std::uint8_t z)
{
	std::vector<unsigned char> rez;

	auto type = lastBlock.getType();
	if (type == BlockTypes::structureBase)
	{
		auto found = blockData.baseBlocks.find(fromBlockPosInChunkToHashValue(x, y, z));

		if (found != blockData.baseBlocks.end())
		{
			found->second.formatIntoData(rez);
			blockData.baseBlocks.erase(found);
		}

	}if (isChest(type))
	{
		auto found = blockData.chestBlocks.find(fromBlockPosInChunkToHashValue(x, y, z));

		if (found != blockData.chestBlocks.end())
		{
			found->second.formatIntoData(rez);
			blockData.chestBlocks.erase(found);
		}
	}

	return rez;
}

void Chunk::addExtraDataToBlock(std::vector<unsigned char> &data, unsigned char x, unsigned char y, unsigned char z)
{

	//todo change later to unsafe get!
	auto b = this->safeGet(x, y, z);

	permaAssertComment(b, "error in addExtraDataToBlock");

	if (b)
	{
	
		auto type = b->getType();

		if(type == BlockTypes::structureBase)
		{
			BaseBlock baseBlock;
			size_t _ = 0;
			if(baseBlock.readFromBuffer(data.data(), data.size(), _))
			{
				auto writePlace = blockData.getOrCreateBaseBlock(x, y, z);
				*writePlace = baseBlock;
			}
		
		}


	}


}



void ChunkData::clearLightLevels()
{

	for (int x = 0; x < CHUNK_SIZE; x++)
		for (int z = 0; z < CHUNK_SIZE; z++)
			for (int y = 0; y < CHUNK_HEIGHT; y++)
			{
				unsafeGet(x, y, z).lightLevel = 0;
			}

}



int modBlockToChunk(int x)
{
	if (x < 0)
	{
		x = -x;
		x--;
		return CHUNK_SIZE - (x % CHUNK_SIZE) - 1;
	}
	else
	{
		return x % CHUNK_SIZE;
	}
}

glm::ivec2 modBlockToChunk(glm::ivec2 x)
{
	return glm::ivec2(modBlockToChunk(x.x), modBlockToChunk(x.y));
}
