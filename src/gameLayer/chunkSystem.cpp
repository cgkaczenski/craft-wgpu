#define NO_MIN_MAX
#include "chunkSystem.h"
#include <glm/vec2.hpp>
#include "threadStuff.h"
#include <algorithm>
#include <glm/glm.hpp>
#include "multyPlayer/createConnection.h"
#include <iostream>
#include <rendering/camera.h>
#include <lightSystem.h>
#include <platformTools.h>
#include <cmath>
#include <gameplay/gameplayRules.h>
#include <rendering/renderSettings.h>
#include <gameplay/entityManagerClient.h>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

// Optimization roadmap O0: what the bakes cost the frames (see
// printChunkBakeStats).
namespace
{
	struct BakeStats
	{
		uint64_t frames = 0;        // ChunkSystem::update calls that reached the bake step
		uint64_t bakingFrames = 0;  // of them, with at least one chunk to bake
		uint64_t mainBakes = 0;     // chunks baked by the main thread
		uint64_t workerBakes = 0;   // chunks baked by the workers
		uint64_t framesWithWorkers = 0;
		double bakeMs = 0;          // the whole bake step, main bake + wait + upload
		double waitMs = 0;          // of it, waiting for the workers
		double uploadMs = 0;        // of it, sending the workers' faces to the GPU
		std::vector<float> bakingFrameMs; // the bake step, per frame with something to bake
	} bakeStats;

	double msSince(std::chrono::steady_clock::time_point start)
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	}
}


Block *ChunkSystem::getBlockAndData(glm::ivec3 blockPos, std::vector<unsigned char> &data, Chunk *&chunk)
{
	data.clear();
	Block *b = getBlockSafeAndChunk(blockPos.x, blockPos.y, blockPos.z, chunk);
	if (!b) { return 0; }

	auto type = b->getType();
	
	glm::ivec3 chunkPos = glm::ivec3(modBlockToChunk(blockPos.x), blockPos.y, modBlockToChunk(blockPos.z));

	if (type == BlockTypes::structureBase)
	{
		auto foundBlock = chunk->blockData.getBaseBlock(chunkPos.x, chunkPos.y, chunkPos.z);
		if (foundBlock)
		{
			foundBlock->formatIntoData(data);
		}

	}
	else if (isChest(type))
	{
		auto foundBlock = chunk->blockData.getChestBlock(chunkPos.x, chunkPos.y, chunkPos.z);
		if (foundBlock)
		{
			foundBlock->formatIntoData(data);
		}
	}
	
	return b;
}

Chunk *ChunkSystem::getChunksInMatrixSpaceUnsafe(int x, int z)
{
	return loadedChunks[x * squareSize + z];
}

Chunk* ChunkSystem::getChunkSafeFromMatrixSpace(int x, int z)
{
	if (x < 0 || z < 0 || x >= squareSize || z >= squareSize)
	{
		return nullptr;
	}
	else
	{
		return getChunksInMatrixSpaceUnsafe(x, z);
	}
}

int ChunkSystem::effectiveSquare() const
{
	return loadSquare > 0 ? std::min(loadSquare, squareSize) : squareSize;
}

void ChunkSystem::setLoadSquare(int square)
{
	loadSquare = std::max(square, 0);
}

void ChunkSystem::init(int squareDistance)
{
	created = 0;
	squareSize = squareDistance;
	loadedChunks.resize(squareDistance * squareDistance, nullptr);
}

void ChunkSystem::changeRenderDistance(int squareDistance, bool notifyServer)
{

	if (squareSize == squareDistance) { return; }
	if (squareDistance > 102) { squareDistance = 102; }
	if (squareDistance < 2) { squareDistance = 2; }

	cleanup(notifyServer);

	init(squareDistance);

}

void ChunkSystem::cleanup(bool notifyServer)
{
	dropAllChunks(notifyServer);
	//threadPool.cleanup();
}

int tryTakeTask(ThreadPool &threadPool)
{

	for (int i = 0; i < threadPool.taskTaken.size(); i++)
	{
		if (!threadPool.taskTaken[i].exchange(true)) // If the flag was not set
		{
			return i;
		}
	}
	return -1;
}



struct ChunkTask
{
	Chunk *chunk = 0;

	Chunk *left = 0;
	Chunk *right = 0;
	Chunk *front = 0;
	Chunk *back = 0;
	Chunk *frontLeft = 0;
	Chunk *frontRight = 0;
	Chunk *backLeft = 0;
	Chunk *backRight = 0;
};
static std::vector<ChunkTask> chunkVectorCopyNoNullsOnlyToBake;
static glm::ivec2 minPosGlobal;
static glm::ivec3 playerBlockPositionGlobal;
static Renderer *mainRenderer;

int lodFullDetailChunks()
{
	// The settings in effect: OURCRAFT_LOD_STRENGTH=0..5 and
	// OURCRAFT_VIEW_DISTANCE override them for test runs, the grass bench's
	// preset while it is on.
	auto lodStrength = lodStrengthInEffect();
	auto viewDist = viewDistanceInEffect();
	if (lodStrength == 0) { return -1; }

	float distPercent[6] = {0, 0.8f, 0.7f, 0.6f, 0.5f, 0.5f};
	int distMax[6] = {99, 30, 24, 16, 12, 8};

	int firstLod = distPercent[lodStrength] * viewDist;
	return std::min(firstLod, (int)distMax[lodStrength]);
}

// Half detail past firstLod chunks, with a chunk's width of give
// (2026-11-25): a chunk at full detail goes to half only past firstLod + 1,
// and one at half detail comes back only within firstLod. Walking back and
// forth across one chunk edge moves every chunk's distance by at most one,
// so no chunk flips with it. Before, the ring at firstLod swapped meshes on
// every crossing, and its far trees and hay bales came and went (snapshots
// 2026-11-25_15-11-12 and 15-11-18).
int determineLodLevel(glm::ivec2 playerChunkPosition, glm::ivec2 chunkPosition, int currentLod)
{
	const int firstLod = lodFullDetailChunks();
	if (firstLod < 0) { return 0; }

	const glm::ivec2 diff = playerChunkPosition - chunkPosition;
	const int distSquared = diff.x * diff.x + diff.y * diff.y;

	if (distSquared > (firstLod + 1) * (firstLod + 1)) { return 1; }
	if (distSquared <= firstLod * firstLod) { return 0; }
	return currentLod;
}

// Returns how many chunks this thread baked (the main thread's count; a
// worker bakes one at most and reports it through outChunk).
int bakeLogicForOneThread(ThreadPool &threadPool,
	std::vector<TransparentCandidate> &transparentCandidates,
	std::vector<int> &opaqueGeometry,
	std::vector<int> &transparentGeometry,
	std::vector<glm::ivec4> &lights, bool isMainThread, bool *updateTransparency,
	bool *updateGeometry, Chunk **outChunk
	)
{
	int currentBaked = 0;
	int currentBakedTransparency = 0;
	int maxToBake = 1; //this frame //max to bake
	int maxToBakeTransparency = 1; //this frame //max to bake

	glm::ivec2 playerChunkPos = glm::ivec2(fromBlockPosToChunkPos(playerBlockPositionGlobal));

	while (true)
	{
		int taskIndex = tryTakeTask(threadPool);
		if (taskIndex < 0) { break; }

		auto chunk = chunkVectorCopyNoNullsOnlyToBake[taskIndex].chunk;

		int x = chunk->data.x - minPosGlobal.x;
		int z = chunk->data.z - minPosGlobal.y;

		if (currentBaked < maxToBake || currentBakedTransparency < maxToBakeTransparency)
		{
			auto left = chunkVectorCopyNoNullsOnlyToBake[taskIndex].left;
			auto right = chunkVectorCopyNoNullsOnlyToBake[taskIndex].right;
			auto front = chunkVectorCopyNoNullsOnlyToBake[taskIndex].front;
			auto back = chunkVectorCopyNoNullsOnlyToBake[taskIndex].back;

			auto frontLeft = chunkVectorCopyNoNullsOnlyToBake[taskIndex].frontLeft;
			auto frontRight = chunkVectorCopyNoNullsOnlyToBake[taskIndex].frontRight;
			auto backLeft = chunkVectorCopyNoNullsOnlyToBake[taskIndex].backLeft;
			auto backRight = chunkVectorCopyNoNullsOnlyToBake[taskIndex].backRight;

			bool baked = 0;
			if (chunk->isDirtyTransparency())
			{
				if (currentBakedTransparency < maxToBakeTransparency)
				{

					if (isMainThread)
					{
						auto b = chunk->bake(left, right,
							front, back, frontLeft, frontRight, backLeft, backRight,
							playerBlockPositionGlobal,
							transparentCandidates, opaqueGeometry, transparentGeometry, lights
							, determineLodLevel(playerChunkPos, {chunk->data.x, chunk->data.z}, chunk->currentLod), *mainRenderer);
						if (b) { currentBakedTransparency++; baked = true; }
					}
					else
					{
				

						auto b = chunk->bakeAndDontSendDataToOpenGl(left, right,
							front, back, frontLeft, frontRight, backLeft, backRight,
							playerBlockPositionGlobal,
							transparentCandidates, opaqueGeometry, transparentGeometry, lights,
							*updateGeometry, *updateTransparency
							, determineLodLevel(playerChunkPos, {chunk->data.x, chunk->data.z}, chunk->currentLod), *mainRenderer);

						//only one chunk for worker threads!
						if (b)
						{
							*outChunk = chunk;
							break;
						}



					}


				}
			}
			else
			{
				if (currentBaked < maxToBake)
				{

					if (isMainThread)
					{
						auto b = chunk->bake(left, right, front, back, frontLeft, frontRight, backLeft, backRight,
							playerBlockPositionGlobal,
							transparentCandidates, opaqueGeometry, transparentGeometry, lights
							, determineLodLevel(playerChunkPos, {chunk->data.x, chunk->data.z}, chunk->currentLod), *mainRenderer);
						if (b) { currentBaked++; baked = true; }
					}
					else
					{

						auto b = chunk->bakeAndDontSendDataToOpenGl(left, right,
							front, back, frontLeft, frontRight, backLeft, backRight,
							playerBlockPositionGlobal,
							transparentCandidates, opaqueGeometry, transparentGeometry, lights,
							*updateGeometry, *updateTransparency
							, determineLodLevel(playerChunkPos, {chunk->data.x, chunk->data.z}, chunk->currentLod), *mainRenderer);

						//only one chunk for worker threads!
						if (b)
						{
							*outChunk = chunk;
							break;
						}
					}

				}
			}

			if (baked)
			{
				
				//we can slow down once we have a lot of chunks
				if (taskIndex > 20)
				{
					maxToBake = 1;
					maxToBakeTransparency = 1;
				}
			}
		}
		else
		{
			break;
		}
	}

	return currentBaked + currentBakedTransparency;
}


struct PerThreadData
{
	std::vector<TransparentCandidate> transparentCandidates;
	std::vector<int> opaqueGeometry;
	std::vector<int> transparentGeometry;
	std::vector<glm::ivec4> lights;
	bool updateTransparency = 0;
	bool updateGeometry = 0;
	Chunk *chunk = 0;

} perThreadData[ThreadPool::MAX_THREADS] = {};

void bakeWorkerThread(int index, ThreadPool &threadPool)
{

	//std::cout << "Weaked up thread CHUNK BAKER! " << index << "\n";

	while (threadPool.running[index])
	{
		//wait for work...
		if (threadPool.threIsWork[index])
		{
			//while (true)
			{
				//if (!threadPool.running[index]) 
				//{
				//	//early exit in case the game wants us to close
				//	threadPool.threIsWork[index] = false;
				//	break;  
				//}

				auto &data = perThreadData[index];
				data.chunk = nullptr;

				bakeLogicForOneThread(threadPool, data.transparentCandidates, 
					data.opaqueGeometry, data.transparentGeometry, data.lights, false, 
					&data.updateTransparency, &data.updateGeometry, 
					&data.chunk);

				//
				////std::cout << index << " took task " << taskIndex << '\n';
				//Profiler *p = 0;
				//if (taskIndex == 0) { p = &gameTickProfiler; }
				//
				////tick
				//doGameTick(tickDeltaTime, tickDeltaTimeMs, currentTimer,
				//	chunkRegionsData[taskIndex].chunkCache,
				//	chunkRegionsData[taskIndex].orphanEntities,
				//	chunkRegionsData[taskIndex].seed,
				//	chunkRegionsData[taskIndex].waitingTasks,
				//	*worldSaver, p
				//);

			
			}

			//done work
			threadPool.threIsWork[index] = false;
		}


	}

	//std::cout << "CLOSED THREAD CHUNK BAKER! " << index << "\n";
}

// ---- Optimization roadmap O1: chunks baked alongside the frames ---------
//
// Before, ChunkSystem::update handed a few dirty chunks to the bake pool,
// baked one or two on the main thread itself, and waited for all of them:
// the frame paid for every bake it started. Here the main thread only hands
// out jobs and picks up finished ones. A job is a *copy*: the chunk's blocks
// and, from each of its eight neighbours, the one column-wide border the bake
// reads (Chunk::bake reaches a neighbour only through justGetBlock, which
// always reads its edge). The copy is taken on the main thread, so the frame
// can keep changing the real chunks (block edits, the light system, chunks
// arriving and leaving) while a worker bakes. A chunk changed while its job
// is out is dirty again when the result comes in, so it bakes once more.
// The chunks the player edited this frame (BakeNow) still bake on the main
// thread at once, as before, so a broken block goes in the same frame.
namespace asyncBake
{
	// Neighbour order, as in ChunkTask: left, right, front, back, frontLeft,
	// frontRight, backLeft, backRight; and each one's offset in chunks.
	constexpr int neighbourDx[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
	constexpr int neighbourDz[8] = {0, 0, 1, -1, 1, 1, -1, -1};

	struct Job
	{
		Chunk *target = nullptr; // the real chunk: the main thread's only
		bool cancelled = false;  // main thread only
		Renderer *renderer = nullptr;
		int lod = 0;
		glm::ivec3 playerPosition = {};
		std::unique_ptr<Chunk> copy;          // the chunk
		std::unique_ptr<Chunk> neighbours[8]; // their borders only
		bool present[8] = {};
		std::vector<TransparentCandidate> transparentCandidates;
		std::vector<int> opaqueGeometry, transparentGeometry;
		std::vector<glm::ivec4> lights;
		bool updateGeometry = false, updateTransparency = false;
	};

	struct Pool
	{
		std::vector<std::thread> threads;
		std::mutex mutex;
		std::condition_variable wake;
		std::deque<Job *> todo;
		std::vector<Job *> done;
		bool stopping = false;

		// The main thread's alone.
		std::vector<std::unique_ptr<Job>> jobs;
		std::vector<Job *> idle;
		std::vector<Job *> out; // handed out, result not yet taken in

		// At exit, only the threads: the chunks may be gone by then.
		~Pool()
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				stopping = true;
			}
			wake.notify_all();
			for (auto &t : threads) { if (t.joinable()) { t.join(); } }
		}

		void stop()
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				stopping = true;
			}
			wake.notify_all();
			for (auto &t : threads) { if (t.joinable()) { t.join(); } }
			threads.clear();
			{
				std::lock_guard<std::mutex> lock(mutex);
				stopping = false;
				for (Job *j : todo) { idle.push_back(j); }
				for (Job *j : done) { idle.push_back(j); }
				todo.clear();
				done.clear();
			}
			// Results that never came in: those chunks bake again (their dirty
			// flags were cleared when the job was handed out).
			for (Job *j : out)
			{
				if (j->target && !j->cancelled)
				{
					j->target->setBaking(false);
					j->target->setDirty(true);
				}
			}
			out.clear();
		}
	} pool;

	struct Stats
	{
		uint64_t handedOut = 0, takenIn = 0, cancelled = 0, nowBakes = 0;
		double copyMs = 0, takeInMs = 0;
	} stats;

	void worker()
	{
		while (true)
		{
			Job *job = nullptr;
			{
				std::unique_lock<std::mutex> lock(pool.mutex);
				pool.wake.wait(lock, [] { return pool.stopping || !pool.todo.empty(); });
				if (pool.stopping) { return; }
				job = pool.todo.front();
				pool.todo.pop_front();
			}

			Chunk *n[8] = {};
			for (int i = 0; i < 8; i++) { n[i] = job->present[i] ? job->neighbours[i].get() : nullptr; }
			job->copy->bakeAndDontSendDataToOpenGl(n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7],
				job->playerPosition, job->transparentCandidates, job->opaqueGeometry,
				job->transparentGeometry, job->lights, job->updateGeometry, job->updateTransparency,
				job->lod, *job->renderer);

			std::lock_guard<std::mutex> lock(pool.mutex);
			pool.done.push_back(job);
		}
	}

	void setThreads(int count)
	{
		if ((int)pool.threads.size() == count) { return; }
		pool.stop();
		for (int i = 0; i < count; i++) { pool.threads.emplace_back(worker); }
	}

	// The columns of `from` that the bake reads as a neighbour dx, dz away
	// (x and z are chunk offsets): one edge, or one corner column, at both
	// levels of detail.
	void copyBorder(Chunk &to, Chunk &from, int dx, int dz)
	{
		to.data.x = from.data.x;
		to.data.z = from.data.z;
		const auto range = [](int d, int size, int &first, int &last)
		{
			if (d < 0) { first = last = size - 1; }      // the chunk to the -x (or -z) side: its far edge
			else if (d > 0) { first = last = 0; }        // to the + side: its near edge
			else { first = 0; last = size - 1; }
		};
		int x0, x1, z0, z1;
		range(dx, CHUNK_SIZE, x0, x1);
		range(dz, CHUNK_SIZE, z0, z1);
		for (int x = x0; x <= x1; x++)
			for (int z = z0; z <= z1; z++)
			{
				std::memcpy(to.data.blocks[x][z], from.data.blocks[x][z], sizeof(from.data.blocks[x][z]));
			}
		range(dx, CHUNK_SIZE / 2, x0, x1);
		range(dz, CHUNK_SIZE / 2, z0, z1);
		for (int x = x0; x <= x1; x++)
			for (int z = z0; z <= z1; z++)
			{
				std::memcpy(to.chunkLod1[x][z], from.chunkLod1[x][z], sizeof(from.chunkLod1[x][z]));
			}
	}

	Job *takeIdleJob()
	{
		if (pool.idle.empty())
		{
			pool.jobs.push_back(std::make_unique<Job>());
			Job *j = pool.jobs.back().get();
			j->copy = std::make_unique<Chunk>();
			for (auto &n : j->neighbours) { n = std::make_unique<Chunk>(); }
			return j;
		}
		Job *j = pool.idle.back();
		pool.idle.pop_back();
		return j;
	}

	// Copies the chunk and its neighbours' borders and hands the job out.
	// The real chunk's dirty flags are cleared now, as the bake would clear
	// them: anything that dirties it while the job is out shows when the
	// result comes back.
	void handOut(const ChunkTask &t, int lod, glm::ivec3 playerPosition, Renderer &renderer)
	{
		const auto start = std::chrono::steady_clock::now();
		Job *job = takeIdleJob();
		job->target = t.chunk;
		job->cancelled = false;
		job->renderer = &renderer;
		job->lod = lod;
		job->playerPosition = playerPosition;

		Chunk &copy = *job->copy;
		copy.data = t.chunk->data;
		std::memcpy(copy.chunkLod1, t.chunk->chunkLod1, sizeof(copy.chunkLod1));
		copy.flags = t.chunk->flags;
		copy.currentLod = t.chunk->currentLod;

		Chunk *neighbours[8] = {t.left, t.right, t.front, t.back, t.frontLeft, t.frontRight, t.backLeft, t.backRight};
		for (int i = 0; i < 8; i++)
		{
			job->present[i] = neighbours[i] != nullptr;
			if (neighbours[i]) { copyBorder(*job->neighbours[i], *neighbours[i], neighbourDx[i], neighbourDz[i]); }
		}

		t.chunk->setDirty(false);
		t.chunk->setDirtyTransparency(false);
		t.chunk->setBaking(true);
		pool.out.push_back(job);
		stats.handedOut++;
		stats.copyMs += msSince(start);

		{
			std::lock_guard<std::mutex> lock(pool.mutex);
			pool.todo.push_back(job);
		}
		pool.wake.notify_one();
	}

	// The finished jobs: their faces go to the GPU and what the bake learned
	// (the level of detail, the half-detail blocks, which neighbours it saw)
	// goes into the real chunk. Returns how many were taken in.
	int takeInFinished()
	{
		const auto start = std::chrono::steady_clock::now();
		std::vector<Job *> finished;
		{
			std::lock_guard<std::mutex> lock(pool.mutex);
			finished.swap(pool.done);
		}
		int taken = 0;
		for (Job *job : finished)
		{
			pool.out.erase(std::find(pool.out.begin(), pool.out.end(), job));
			if (!job->cancelled)
			{
				Chunk *c = job->target;
				c->setBaking(false);
				c->currentLod = job->copy->currentLod;
				if (job->updateGeometry)
				{
					std::memcpy(c->chunkLod1, job->copy->chunkLod1, sizeof(c->chunkLod1));
					c->setNeighbourToLeft(job->present[0]);
					c->setNeighbourToRight(job->present[1]);
					c->setNeighbourToFront(job->present[2]);
					c->setNeighbourToBack(job->present[3]);
					c->setNeighbourToFrontLeft(job->present[4]);
					c->setNeighbourToFrontRight(job->present[5]);
					c->setNeighbourToBackLeft(job->present[6]);
					c->setNeighbourToBackRight(job->present[7]);
				}
				c->sendDataToOpenGL(job->updateGeometry, job->updateTransparency, job->transparentCandidates,
					job->opaqueGeometry, job->transparentGeometry, job->lights);
				taken++;
			}
			job->target = nullptr;
			pool.idle.push_back(job);
		}
		stats.takenIn += taken;
		stats.takeInMs += msSince(start);
		return taken;
	}

	void cancel(Chunk *c)
	{
		if (!c || !c->isBaking()) { return; }
		for (Job *job : pool.out)
		{
			if (job->target == c && !job->cancelled)
			{
				job->cancelled = true;
				stats.cancelled++;
			}
		}
		c->setBaking(false);
	}
}

void printChunkBakeStats()
{
	BakeStats &s = bakeStats;
	if (!s.frames) { return; }
	std::vector<float> times = s.bakingFrameMs;
	std::sort(times.begin(), times.end());
	const auto percentile = [&](double p) -> float
	{
		if (times.empty()) { return 0; }
		const size_t rank = (size_t)std::ceil(p / 100.0 * (double)times.size());
		return times[std::min(times.size() - 1, rank > 0 ? rank - 1 : 0)];
	};
	std::cout << "chunk bakes: " << s.mainBakes + s.workerBakes << " chunks (" << s.mainBakes << " on the main thread, "
		<< s.workerBakes << " on workers, which ran in " << s.framesWithWorkers << " frames) in " << s.bakingFrames
		<< " of " << s.frames << " frames; the bake step took " << s.bakeMs << " ms in all (waiting on workers "
		<< s.waitMs << ", uploading their faces " << s.uploadMs << "); per frame that baked: 50% " << percentile(50)
		<< " ms, 90% " << percentile(90) << ", 99% " << percentile(99) << ", slowest " << (times.empty() ? 0.f : times.back())
		<< "\n";
	const auto &a = asyncBake::stats;
	if (a.handedOut || a.nowBakes)
	{
		std::cout << "chunk bakes alongside the frames (O1): " << a.handedOut << " jobs handed out (copying them "
			<< a.copyMs << " ms in all), " << a.takenIn << " results taken in (" << a.takeInMs << " ms, their upload), "
			<< a.cancelled << " thrown away (the chunk left or was edited), " << a.nowBakes
			<< " edited chunks baked in the frame\n";
	}
	printGreedyMeshingStats();
	asyncBake::stats = {};
	s = {};
}

static void cancelAsyncBake(Chunk *c) { asyncBake::cancel(c); }

void stopAsyncChunkBaking()
{
	asyncBake::pool.stop();
}

//x and z are the block positions of the player
void ChunkSystem::update(glm::ivec3 playerBlockPosition, float deltaTime, UndoQueue &undoQueue
	, LightSystem &lightSystem, InteractionData &interaction, ThreadPool &threadPool, Renderer &renderer
	, ClientEntityManager &clientEntityManager)
{


	lastPlayerPos.x = playerBlockPosition.x;
	lastPlayerPos.y = playerBlockPosition.z;

	//index of the chunk
	int x = divideChunk(playerBlockPosition.x);
	int z = divideChunk(playerBlockPosition.z);

	//bottom left most chunk and top right most chunk of my array
	glm::ivec2 minPos = glm::ivec2(x, z) - glm::ivec2(squareSize / 2, squareSize / 2);
	glm::ivec2 maxPos = glm::ivec2(x, z) + glm::ivec2(squareSize / 2 + squareSize % 2, squareSize / 2 + squareSize % 2);
	//exclusive max

	auto checkChunkInRadius = [&](glm::ivec2 pos)
	{
		//glm::vec2 center{squareSize / 2,squareSize / 2};
		//center -= glm::vec2(pos);
		//
		//return std::sqrt(glm::dot(center, center)) <= (squareSize/2);

		return isChunkInRadius({playerBlockPosition.x, playerBlockPosition.z},
			pos + cornerPos);
	};

	cornerPos = minPos;



#pragma region set chunk in matrix

	// Also when the loaded square changed (the weather's fog): the ring
	// outside it goes, as when the player walks away from it.
	if (!created || lastX != x || lastZ != z || lastLoadSquare != effectiveSquare())
	{
		lastLoadSquare = effectiveSquare();
		shouldUpdateLights = true;

		std::vector<Chunk*> newChunkVector;
		newChunkVector.resize(squareSize * squareSize);

		//copy old chunks from the old chunk vector to the new one if they are kept
		for (int i = 0; i < squareSize * squareSize; i++)
		{
			if (loadedChunks[i] == nullptr) { continue; }

			glm::ivec2 chunkPos;
			chunkPos.x = loadedChunks[i]->data.x;
			chunkPos.y = loadedChunks[i]->data.z;

			if (
				chunkPos.x >= minPos.x &&
				chunkPos.y >= minPos.y &&
				chunkPos.x < maxPos.x &&
				chunkPos.y < maxPos.y &&
				checkChunkInRadius(chunkPos-minPos)
				)
			{
				glm::ivec2 chunkPosRelToSystem = chunkPos - minPos;

				newChunkVector[chunkPosRelToSystem.x * squareSize + chunkPosRelToSystem.y] = loadedChunks[i];

				loadedChunks[i] = nullptr;
			}
			else
			{	

				Packet p = {};
				p.cid = getConnectionData().cid;
				p.header = headerClientDroppedChunk;

				Packet_ClientDroppedChunk packetData = {};
				packetData.chunkPos.x = loadedChunks[i]->data.x;
				packetData.chunkPos.y = loadedChunks[i]->data.z;

				sendPacket(getConnectionData().server,
					p, (char *)&packetData, sizeof(packetData), 1,
					channelPlayerPositions);


				auto &chunkData = loadedChunks[i]->data;
				for (int x = 0; x < CHUNK_SIZE; x++)
					for (int z = 0; z < CHUNK_SIZE; z++)
						for (int y = 0; y < CHUNK_HEIGHT; y++)
						{
							clientEntityManager.removeBlockEntity({x + chunkData.x * CHUNK_SIZE,y,z + chunkData.z * CHUNK_SIZE},
								chunkData.blocks[x][z][y].getType());
						}

				//chunk no longer needed delete it
				dropChunkAtIndexUnsafe(i);
			}
		}

		loadedChunks = std::move(newChunkVector);
	}

#pragma endregion

	//don't call chunk position related things untill this line!

#pragma region add lights
	
	if (!dontUpdateLightSystem)
	{

		// The queue is in chunk space; c is the chunk's place in the grid
		// now. The grid has moved with the player above, so the grid place
		// it was received at may hold another chunk by now: that left the
		// spawn's chunks without sky light.
		for (auto &chunkPos : chunksToAddLight)
		{
			const glm::ivec2 c = chunkPos - cornerPos;
			auto chunk = getChunkSafeFromMatrixSpace(c.x, c.y);
			if (!chunk) { continue; }
			
			int xStart = chunk->data.x * CHUNK_SIZE;
			int ZStart = chunk->data.z * CHUNK_SIZE;

			lightSystem.setSunlightForAnEntireChunk(*chunk, *this);

			auto leftNeighbour = getChunkSafeFromMatrixSpace(c.x - 1, c.y);
			auto rightNeighbour = getChunkSafeFromMatrixSpace(c.x + 1, c.y);
			auto frontNeighbour = getChunkSafeFromMatrixSpace(c.x, c.y + 1);
			auto backNeighbour = getChunkSafeFromMatrixSpace(c.x, c.y - 1);

			auto propagateLight = [&](Chunk *neighbour, glm::ivec3 darkBlock,
				glm::ivec3 lightBlock,
				glm::ivec3 absolutPositionLight)
			{
				auto &b = neighbour->unsafeGet(lightBlock.x, lightBlock.y, lightBlock.z);
				auto &b2 = chunk->unsafeGet(darkBlock.x, darkBlock.y, darkBlock.z);

				// Only where it brightens this side: with the sky light filled
				// in above, most of the edge is already as bright.
				if (b.getSkyLight() > b2.getSkyLight() + 1)
				{
					if (!b2.isOpaque())
					{
						lightSystem.addSunLight(*this, 
							{absolutPositionLight.x, absolutPositionLight.y, absolutPositionLight.z},
							b.getSkyLight());
					}
				}

				if (b.getLight() > b2.getLight() + 1)
				{
					if (!b2.isOpaque())
					{
						lightSystem.addLight(*this,
							{absolutPositionLight.x, absolutPositionLight.y, absolutPositionLight.z},
							b.getLight());
					}
				}
			};


			if (leftNeighbour)
			{
				for (int z = 0; z < CHUNK_SIZE; z++)
				{
					for (int y = 0; y < CHUNK_HEIGHT - 2; y++)
					{
						propagateLight(leftNeighbour, {0, y, z}, {CHUNK_SIZE - 1, y, z},
							{xStart - 1, y, ZStart + z});
					}
				}
			}

			if (rightNeighbour)
			{
				for (int z = 0; z < CHUNK_SIZE; z++)
				{
					for (int y = 0; y < CHUNK_HEIGHT - 2; y++)
					{
						propagateLight(rightNeighbour, {CHUNK_SIZE - 1, y, z}, {0, y, z},
							{xStart + CHUNK_SIZE, y, ZStart + z}
							);
					}
				}
			}
			
			if (frontNeighbour)
			{
				for (int x = 0; x < CHUNK_SIZE; x++)
				{
					for (int y = 0; y < CHUNK_HEIGHT - 2; y++)
					{
						propagateLight(frontNeighbour, {x, y, CHUNK_SIZE - 1}, {x, y, 0},
							{xStart + x, y, CHUNK_SIZE + ZStart});
					}
				}
			}

			if (backNeighbour)
			{
				for (int x = 0; x < CHUNK_SIZE; x++)
				{
					for (int y = 0; y < CHUNK_HEIGHT - 2; y++)
					{
						propagateLight(backNeighbour, {x, y, 0}, {x, y, CHUNK_SIZE - 1},
							{xStart + x, y, ZStart - 1});
					}
				}
			}

		}
	
	}
		
	chunksToAddLight.clear();

#pragma endregion

	glm::ivec2 playerChunkPos = fromBlockPosToChunkPos(playerBlockPosition);

	if (lastPlayerBlockPosition != playerBlockPosition)
	{
		//player moved sooooo update transparency
		Chunk *c[9] = {};
		glm::ivec2 positions[9] = {{0,0},{CHUNK_SIZE,0},{-CHUNK_SIZE,0},{0,CHUNK_SIZE},{0,-CHUNK_SIZE},
			{-CHUNK_SIZE,CHUNK_SIZE},{CHUNK_SIZE,-CHUNK_SIZE},{CHUNK_SIZE,CHUNK_SIZE},{-CHUNK_SIZE,-CHUNK_SIZE}
		};

		for (int i = 0; i < 9; i++)
		{
			auto c = getChunkSafeFromBlockPos(playerBlockPosition.x + positions[i].x,
				playerBlockPosition.z + positions[i].y);

			if (c)
			{
				c->setDirtyTransparency(true);
			}

		}
	}


	created = 1;
	lastX = x;
	lastZ = z;
	lastPlayerBlockPosition = playerBlockPosition;



#pragma region bake


	chunkVectorCopyNoNullsOnlyToBake.clear();

	chunkVectorCopyNoNullsOnlyToBake.reserve(loadedChunks.size());

	// O1: chunks bake alongside the frames when the setting says so and
	// there is a worker thread to do it.
	const int workerSetting = getShadingSettings().workerThreadsForBaking;
	const bool bakeAlongside = asyncChunkBakingInEffect() && workerSetting > 0;
	static std::vector<ChunkTask> bakeNowTasks;
	bakeNowTasks.clear();
	double takeInMs = 0;
	if (bakeAlongside)
	{
		threadPool.setThreadsNumber(0, bakeWorkerThread); // the old pool's threads, idle
		asyncBake::setThreads(workerSetting);
		const auto takeInStart = std::chrono::steady_clock::now();
		bakeStats.workerBakes += asyncBake::takeInFinished();
		takeInMs = msSince(takeInStart);
	}
	else
	{
		asyncBake::setThreads(0);
	}
	::minPosGlobal = minPos;
	::playerBlockPositionGlobal = playerBlockPosition;
	::mainRenderer = &renderer;

	bool close = 0;
	int totalChunks = 0;
	int notLoadedChunks = 0;
	for (auto &c : loadedChunks)
	{
		if (c)
		{
			int lod = determineLodLevel(playerChunkPos, {c->data.x, c->data.z}, c->currentLod);
			totalChunks++;
			if (c->isDontDrawYet() == true) { c->setDontDrawYet(false); continue; }

			if (c->isBaking())
			{
				// O1: a worker has it. If the player has just edited it, its
				// job is thrown away and it bakes in the frame below.
				if (bakeAlongside && c->isBakeNow()) { cancelAsyncBake(c); }
				else { continue; }
			}
			if (c->forShureShouldntbake(lod)) { c->setBakeNow(false); continue; }

			int x = c->data.x - minPos.x;
			int z = c->data.z - minPos.y;

			auto left = getChunkSafeFromMatrixSpace(x - 1, z);
			auto right = getChunkSafeFromMatrixSpace(x + 1, z);
			auto front = getChunkSafeFromMatrixSpace(x, z + 1);
			auto back = getChunkSafeFromMatrixSpace(x, z - 1);

			auto frontLeft = getChunkSafeFromMatrixSpace(x - 1, z + 1);
			auto frontRight = getChunkSafeFromMatrixSpace(x + 1, z + 1);
			auto backLeft = getChunkSafeFromMatrixSpace(x - 1, z - 1);
			auto backRight = getChunkSafeFromMatrixSpace(x + 1, z - 1);

			if (c->shouldBake(left, right, front, back, frontLeft, frontRight,
				backLeft, backRight, lod))
			{
				ChunkTask t;
				t.chunk = c;

				t.left = left;
				t.right = right;
				t.front = front;
				t.back = back;
				t.frontLeft = frontLeft;
				t.frontRight = frontRight;
				t.backLeft = backLeft;
				t.backRight = backRight;

				if (bakeAlongside && c->isBakeNow())
				{
					bakeNowTasks.push_back(t);
				}
				else
				{
					chunkVectorCopyNoNullsOnlyToBake.push_back(t);
				}
			}
			c->setBakeNow(false);
			

		}
	}

	notLoadedChunks = chunkVectorCopyNoNullsOnlyToBake.size();
	float chunkRatio = 0;
	if (totalChunks != 0)
	{
		chunkRatio = (float)notLoadedChunks / (float)totalChunks;
	}
	
	std::sort(chunkVectorCopyNoNullsOnlyToBake.begin(), chunkVectorCopyNoNullsOnlyToBake.end(),
		[x, z](ChunkTask & a, ChunkTask & b)
			{
				//if (a == nullptr) { return false; }
				//if (b == nullptr) { return true; }
				
				int ax = a.chunk->data.x - x;
				int az = a.chunk->data.z - z;
	
				int bx = b.chunk->data.x - x;
				int bz = b.chunk->data.z - z;
	
				unsigned long reza = ax * ax + az * az;
				unsigned long rezb = bx * bx + bz * bz;
	
				return reza < rezb;
			}
		);

	//we only keep a few chunks as tasks
	if (chunkVectorCopyNoNullsOnlyToBake.size() > 100 + threadPool.currentCounter)
	{
		chunkVectorCopyNoNullsOnlyToBake.resize(100 + threadPool.currentCounter);
	}
	
	threadPool.taskTaken.resize(chunkVectorCopyNoNullsOnlyToBake.size());
	for (auto &i : threadPool.taskTaken) { i = 0; }


	if (bakeAlongside)
	{
		const auto launchStart = std::chrono::steady_clock::now();
		// O1. The chunks the player edited bake here and now, as before.
		static std::vector<TransparentCandidate> nowTransparentCandidates;
		static std::vector<int> nowOpaque, nowTransparent;
		static std::vector<glm::ivec4> nowLights;
		int nowBaked = 0;
		for (auto &t : bakeNowTasks)
		{
			t.chunk->bake(t.left, t.right, t.front, t.back, t.frontLeft, t.frontRight, t.backLeft, t.backRight,
				playerBlockPosition, nowTransparentCandidates, nowOpaque, nowTransparent, nowLights,
				determineLodLevel(playerChunkPos, {t.chunk->data.x, t.chunk->data.z}, t.chunk->currentLod), renderer);
			nowBaked++;
		}
		asyncBake::stats.nowBakes += nowBaked;

		// The rest, nearest first, to the workers: up to two jobs a thread
		// out at once, so a thread never waits for the next frame for work.
		const int room = 2 * workerSetting - (int)asyncBake::pool.out.size();
		for (int i = 0; i < (int)chunkVectorCopyNoNullsOnlyToBake.size() && i < room; i++)
		{
			const ChunkTask &t = chunkVectorCopyNoNullsOnlyToBake[i];
			asyncBake::handOut(t, determineLodLevel(playerChunkPos, {t.chunk->data.x, t.chunk->data.z}, t.chunk->currentLod),
				playerBlockPosition, renderer);
		}

		// Comparable with the old path's step: taking the workers' results in
		// (their upload), the main thread's bakes and handing jobs out.
		const double stepMs = takeInMs + msSince(launchStart);
		const bool anything = nowBaked > 0 || !chunkVectorCopyNoNullsOnlyToBake.empty() || !asyncBake::pool.out.empty();
		bakeStats.frames++;
		bakeStats.mainBakes += nowBaked;
		if (anything)
		{
			bakeStats.bakingFrames++;
			bakeStats.bakeMs += stepMs;
			bakeStats.uploadMs += takeInMs;
			bakeStats.bakingFrameMs.push_back((float)stepMs);
		}
		if (!asyncBake::pool.threads.empty()) { bakeStats.framesWithWorkers++; }
	}
	else
	{
		//launch work!

		const auto bakeStart = std::chrono::steady_clock::now();
		const bool anythingToBake = !chunkVectorCopyNoNullsOnlyToBake.empty();
		const int workers = threadPool.currentCounter;

		threadPool.setThrerIsWork();

		static std::vector<TransparentCandidate> transparentCandidates;
		static std::vector<int> opaqueGeometry;
		static std::vector<int> transparentGeometry;
		static std::vector<glm::ivec4> lights;
		const int mainBaked = bakeLogicForOneThread(threadPool, transparentCandidates, 
			opaqueGeometry, transparentGeometry, lights, true, 0,0,0);

		const auto waitStart = std::chrono::steady_clock::now();
		threadPool.waitForEveryoneToFinish();
		const double waitMs = msSince(waitStart);
		const auto uploadStart = std::chrono::steady_clock::now();
		int workerBaked = 0;

		//send the rest of the data to OpenGL!
		for (int t = 0; t < threadPool.currentCounter; t++)
		{
			auto &data = perThreadData[t];
			if (data.chunk)
			{
				data.chunk->sendDataToOpenGL(data.updateGeometry, data.updateTransparency,
					data.transparentCandidates, data.opaqueGeometry, data.transparentGeometry,
					data.lights);
				workerBaked++;
			}

		}

		{
			const double uploadMs = msSince(uploadStart);
			const double stepMs = msSince(bakeStart);
			bakeStats.frames++;
			bakeStats.mainBakes += mainBaked;
			bakeStats.workerBakes += workerBaked;
			if (workers > 0 && anythingToBake) { bakeStats.framesWithWorkers++; }
			if (anythingToBake)
			{
				bakeStats.bakingFrames++;
				bakeStats.bakeMs += stepMs;
				bakeStats.waitMs += waitMs;
				bakeStats.uploadMs += uploadMs;
				bakeStats.bakingFrameMs.push_back((float)stepMs);
			}
		}


		//update worker threads
		int maxThreads = getShadingSettings().workerThreadsForBaking;
		if (chunkRatio < 0.4) { maxThreads /= 2; }
		if (chunkRatio < 0.2) { maxThreads = 0; }

		threadPool.setThreadsNumber(maxThreads, bakeWorkerThread);
	}


	//for (int i = 0; i < chunkVectorCopyNoNullsOnlyToBake.size(); i++)
	//{
	//	
	//
	//}

#pragma endregion

	

	
}

bool isChunkInRadius(glm::ivec2 playerPos, glm::ivec2 chunkPos, int squareSize)
{

	playerPos.x = divideChunk(playerPos.x);
	playerPos.y = divideChunk(playerPos.y);

	glm::vec2 diff = playerPos - chunkPos;

	return std::sqrt(glm::dot(diff, diff)) <= (squareSize / 2) - 0.1;

}

bool ChunkSystem::isChunkInRadius(glm::ivec2 playerPos, glm::ivec2 chunkPos)
{
	return ::isChunkInRadius(playerPos, chunkPos, effectiveSquare());
}

bool ChunkSystem::isChunkInRadiusAndBounds(glm::ivec2 playerPos, 
	glm::ivec2 chunkPos)
{

	int x = chunkPos.x - cornerPos.x;
	int z = chunkPos.y - cornerPos.y;

	if (x < 0 || z < 0 || x >= squareSize || z >= squareSize) { return 0; }

	return isChunkInRadius(playerPos, chunkPos);

}

bool ChunkSystem::shouldRecieveEntity(glm::dvec3 entityPos)
{	
	return isChunkInRadiusAndBounds(lastPlayerPos, 
		{divideChunk(entityPos.x), divideChunk(entityPos.z)});
}

Chunk *ChunkSystem::getChunkSafeFromBlockPos(int x, int z)
{

	auto p = fromBlockPosToMatrixSpace(x, z);

	auto c = getChunkSafeFromMatrixSpace(p.x, p.y);
	return c;
}

Chunk *ChunkSystem::getChunkSafeFromChunkPos(int x, int z)
{
	auto c = getChunkSafeFromMatrixSpace(x - cornerPos.x, z - cornerPos.y);
	return c;
}

glm::ivec2 ChunkSystem::fromBlockPosToMatrixSpace(int x, int z)
{
	int divideX = divideChunk(x);
	int divideZ = divideChunk(z);

	return{divideX - cornerPos.x, divideZ - cornerPos.y};
}

glm::ivec2 ChunkSystem::fromMatrixSpaceToChunkSpace(int x, int z)
{
	return glm::ivec2(x + cornerPos.x, z + cornerPos.y);
}

void ChunkSystem::markChunkEditedFromBlockPos(int x, int z)
{
	if (auto c = getChunkSafeFromBlockPos(x, z)) { c->setBakeNow(true); }
	const int inX = modBlockToChunk(x), inZ = modBlockToChunk(z);
	if (inX == 0) { if (auto c = getChunkSafeFromBlockPos(x - 1, z)) { c->setBakeNow(true); } }
	if (inX == CHUNK_SIZE - 1) { if (auto c = getChunkSafeFromBlockPos(x + 1, z)) { c->setBakeNow(true); } }
	if (inZ == 0) { if (auto c = getChunkSafeFromBlockPos(x, z - 1)) { c->setBakeNow(true); } }
	if (inZ == CHUNK_SIZE - 1) { if (auto c = getChunkSafeFromBlockPos(x, z + 1)) { c->setBakeNow(true); } }
}

void ChunkSystem::setChunkAndNeighboursFlagDirtyFromBlockPos(int x, int z)
{
	const int o = 5;
	glm::ivec2 offsets[o] = {{0,0}, {-1,0}, {1,0}, {0, -1}, {0, 1}}; 

	for (int i = 0; i < o; i++)
	{
		//todo well this can easily get optimized.

		auto c = getChunkSafeFromBlockPos(x + offsets[i].x, z + offsets[i].y);
		if (c)
		{
			c->setDirty(true);
		}
	}

}

Block* ChunkSystem::getBlockSafe(int x, int y, int z)
{
	Chunk *c = 0;
	return getBlockSafeAndChunk(x, y, z, c);
}

Block *ChunkSystem::getBlockSafe(glm::dvec3 pos)
{
	auto p = from3DPointToBlock(pos);
	return getBlockSafe(p.x, p.y, p.z);
}


Block *ChunkSystem::getBlockSafeAndChunk(int x, int y, int z, Chunk *&chunk)
{
	chunk = nullptr;
	if (y < 0 || y >= CHUNK_HEIGHT) { return nullptr; }

	auto c = getChunkSafeFromBlockPos(x, z);

	if (!c) { return nullptr; }


	chunk = c;

	int modX = modBlockToChunk(x);
	int modZ = modBlockToChunk(z);

	auto b = c->safeGet(modX, y, modZ);

	return b;
}

void ChunkSystem::getBlockSafeWithNeigbhours(int x, int y, int z, 
	Block *&center, Block *&front, Block *&back,
	Block *&top, Block *&bottom, Block *&left, Block *&right)
{

	if (y < -1 || y >= CHUNK_HEIGHT+1) 
	{ 
		center = 0;
		front = 0;
		back = 0;
		top = 0;
		bottom = 0;
		left = 0;
		right = 0;
		return; 
	}
	
	auto centerChunkPos = fromBlockPosToMatrixSpace(x, z);
	auto centerChunk = getChunkSafeFromMatrixSpace(centerChunkPos.x,
		centerChunkPos.y);

	//front = getBlockSafe(x + 1, y, z);
	//back = getBlockSafe(x - 1, y, z);
	//left = getBlockSafe(x, y, z - 1);
	//right = getBlockSafe(x - 1, y, z + 1);
	//top = getBlockSafe(x, y + 1, z);
	//bottom = getBlockSafe(x, y - 1, z);
	//center = getBlockSafe(x, y, z);
	//return;

	if (centerChunk) //[[likely]]
	{
		int centerInChunkPosX = modBlockToChunk(x);
		int centerInChunkPosZ = modBlockToChunk(z);

		if (y > 0)
		{
			bottom = &centerChunk->unsafeGet(centerInChunkPosX, y-1, centerInChunkPosZ);
		}
		else
		{
			bottom = nullptr;
		}

		if (y < CHUNK_SIZE - 1)
		{
			top = &centerChunk->unsafeGet(centerInChunkPosX, y + 1, centerInChunkPosZ);
		}
		else
		{
			top = nullptr;
		}

		if (y >= 0 && y < CHUNK_SIZE)
		{
			center = &centerChunk->unsafeGet(centerInChunkPosX, y, centerInChunkPosZ);

			if (centerInChunkPosX < CHUNK_SIZE - 1)
			{
				front = &centerChunk->unsafeGet(centerInChunkPosX + 1, y, centerInChunkPosZ);
			}
			else
			{
				front = getBlockSafe(x + 1, y, z);
			}

			if (centerInChunkPosX > 0)
			{
				back = &centerChunk->unsafeGet(centerInChunkPosX - 1, y, centerInChunkPosZ);
			}
			else
			{
				back = getBlockSafe(x - 1, y, z);
			}

			if (centerInChunkPosZ > 0)
			{
				left = &centerChunk->unsafeGet(centerInChunkPosX, y, centerInChunkPosZ - 1);
			}else
			{
				left = getBlockSafe(x, y, z - 1);
			}

			if (centerInChunkPosZ < CHUNK_SIZE - 1)
			{
				right = &centerChunk->unsafeGet(centerInChunkPosX, y, centerInChunkPosZ + 1);
			}
			else
			{
				right = getBlockSafe(x, y, z + 1);
			}
		}
		else
		{
			front = 0;
			back = 0;
			left = 0;
			right = 0;
			center = 0;
		}
		
	}
	else
	{
		center = getBlockSafe(x, y, z);
		top = getBlockSafe(x, y + 1, z);
		bottom = getBlockSafe(x, y - 1, z);
		front = getBlockSafe(x + 1, y, z);
		back = getBlockSafe(x - 1, y, z);
		left = getBlockSafe(x, y, z - 1);
		right = getBlockSafe(x - 1, y, z + 1);
	}
}

void ChunkSystem::getBlockSafeWithNeigbhoursStopIfCenterFails(int x, int y, int z, Block *&center,
	Block *&front, Block *&back, Block *&top, Block *&bottom, Block *&left, Block *&right)
{
	if (y < 0 || y >= CHUNK_HEIGHT)
	{
		center = 0;
		front = 0;
		back = 0;
		top = 0;
		bottom = 0;
		left = 0;
		right = 0;
		return;
	}

	int centerChunkX = divideChunk(x);
	int centerChunkZ = divideChunk(z);
	auto centerChunk = getChunkSafeFromMatrixSpace(centerChunkX - cornerPos.x,
		centerChunkZ - cornerPos.y);

	if (centerChunk) //[[likely]]
	{
		int centerInChunkPosX = modBlockToChunk(x);
		int centerInChunkPosZ = modBlockToChunk(z);

		if (y > 0)
		{
			bottom = &centerChunk->unsafeGet(centerInChunkPosX, y - 1, centerInChunkPosZ);
		}
		else
		{
			bottom = nullptr;
		}

		if (y < CHUNK_HEIGHT - 1)
		{
			top = &centerChunk->unsafeGet(centerInChunkPosX, y + 1, centerInChunkPosZ);
		}
		else
		{
			top = nullptr;
		}

		
		center = &centerChunk->unsafeGet(centerInChunkPosX, y, centerInChunkPosZ);

		if (centerInChunkPosX < CHUNK_SIZE - 1)
		{
			front = &centerChunk->unsafeGet(centerInChunkPosX + 1, y, centerInChunkPosZ);
		}
		else
		{
			auto frontChunk = getChunkSafeFromMatrixSpace(centerChunkX - cornerPos.x + 1,
				centerChunkZ - cornerPos.y);
			if (frontChunk)
			{
				front = &frontChunk->unsafeGet(0, y, centerInChunkPosZ);
			}
			else
			{
				front = 0;
			}
		}

		if (centerInChunkPosX > 0)
		{
			back = &centerChunk->unsafeGet(centerInChunkPosX - 1, y, centerInChunkPosZ);
		}
		else
		{
			auto backChunk = getChunkSafeFromMatrixSpace(centerChunkX - cornerPos.x - 1,
				centerChunkZ - cornerPos.y);
			if (backChunk)
			{
				back = &backChunk->unsafeGet(CHUNK_SIZE - 1, y, centerInChunkPosZ);
			}
			else
			{
				back = 0;
			}
		}

		if (centerInChunkPosZ > 0)
		{
			left = &centerChunk->unsafeGet(centerInChunkPosX, y, centerInChunkPosZ - 1);
		}
		else
		{
			auto leftChunk = getChunkSafeFromMatrixSpace(centerChunkX - cornerPos.x,
				centerChunkZ - cornerPos.y - 1);
			if (leftChunk)
			{
				left = &leftChunk->unsafeGet(centerInChunkPosX, y, CHUNK_SIZE - 1);
			}
			else
			{
				left = 0;
			}

		}

		if (centerInChunkPosZ < CHUNK_SIZE - 1)
		{
			right = &centerChunk->unsafeGet(centerInChunkPosX, y, centerInChunkPosZ + 1);
		}
		else
		{
			auto rightChunk = getChunkSafeFromMatrixSpace(centerChunkX - cornerPos.x,
				centerChunkZ - cornerPos.y + 1);
			if (rightChunk)
			{
				right = &rightChunk->unsafeGet(centerInChunkPosX, y, 0);
			}
			else
			{
				right = 0;
			}
		}
		

	}
	else
	{
		center = 0;
		front = 0;
		back = 0;
		top = 0;
		bottom = 0;
		left = 0;
		right = 0;
		return;
	}
}

Block *ChunkSystem::rayCast(glm::dvec3 from, glm::vec3 dir, glm::ivec3 &outPos,
	float maxDist, std::optional<glm::ivec3> &prevBlockForPlace, float &outDist)
{
	float deltaMagitude = 0.01f;
	glm::vec3 delta = glm::normalize(dir) * deltaMagitude;

	glm::dvec3 pos = from;

	prevBlockForPlace = std::nullopt;

	for (float walkedDist = 0.f; walkedDist < maxDist; walkedDist += deltaMagitude)
	{
		outDist = walkedDist;

		glm::ivec3 intPos = from3DPointToBlock(pos);
		outPos = intPos;
		auto b = getBlockSafe(intPos.x, intPos.y, intPos.z);
		
		if (b != nullptr)
		{
			if (!b->air())
			{
				
				bool collide = 0;


				collide = boxColideBlockWithCollider(pos, glm::dvec3(0, 0, 0),
					intPos, b->getCollider());

				if (b->hasSecondCollider())
				{
					collide |= boxColideBlockWithCollider(pos, glm::dvec3(0, 0, 0),
						intPos, b->getSecondCollider());
				}


				if(collide)
				{
					outPos = intPos;
					return b;
				}
				else if (b->isCrossMesh())
				{
					// Through a plant without touching it: a block placed on
					// what is behind goes into the plant's cell, replacing
					// the plant (docs/next-roadmap.md, track 3c).
					prevBlockForPlace = intPos;
				}
				else
				{
					prevBlockForPlace = std::nullopt;
				}
				
			}
			else
			{
				prevBlockForPlace = intPos;
			}
		}

		pos += delta;
	}

	outDist = 0;
	prevBlockForPlace = std::nullopt;
	return nullptr;
}

void ChunkSystem::changeBlockLightStuff(glm::ivec3 pos, int currentSkyLightLevel, 
	int currentNormalLightLevel,
	BlockType oldType, BlockType newType, LightSystem &lightSystem)
{

	if (!isOpaque(oldType) && isOpaque(newType))
	{
		//remove light
		lightSystem.removeSunLight(*this, pos, currentSkyLightLevel);

		lightSystem.removeLight(*this, pos, currentNormalLightLevel);
	}
	else if (isOpaque(oldType) && !isOpaque(newType))
	{
		//add light
		//sky light
		{
			int light = 0;
			auto checkNeighbour = [&](glm::ivec3 pos2, int decrease)
			{
				auto b = getBlockSafe(pos2.x, pos2.y, pos2.z);
				if (b && !b->isOpaque())
				{
					if (!decrease && b->getSkyLight() == 15)
					{
						light = 15;
					}
					else
					{
						light = std::max(light, b->getSkyLight() - 1);
					}
				}
			};

			checkNeighbour({pos.x + 1,pos.y,pos.z}, 1);
			if (light < 15)
				checkNeighbour({pos.x - 1,pos.y,pos.z}, 1);
			if (light < 15)
				checkNeighbour({pos.x,pos.y + 1,pos.z}, 0);
			if (light < 15)
				checkNeighbour({pos.x,pos.y - 1,pos.z}, 1);
			if (light < 15)
				checkNeighbour({pos.x,pos.y,pos.z + 1}, 1);
			if (light < 15)
				checkNeighbour({pos.x,pos.y,pos.z - 1}, 1);

			light = std::max(light, 0);

			if (light > 1)
			{
				lightSystem.addSunLight(*this, pos, light);
			}
			else
			{
				auto b = getBlockSafe(pos.x, pos.y, pos.z);
				if (b)
				{
					b->setSkyLevel(light);
				}
			}
		}

		//normal light
		{
			int light = 0;
			auto checkNeighbour = [&](glm::ivec3 pos2)
			{
				auto b = getBlockSafe(pos2.x, pos2.y, pos2.z);
				if (b && !b->isOpaque())
				{
					light = std::max(light, b->getLight() - 1);
				}
			};

			checkNeighbour({pos.x + 1,pos.y,pos.z});
			if (light < 14)
				checkNeighbour({pos.x - 1,pos.y,pos.z});
			if (light < 14)
				checkNeighbour({pos.x,pos.y + 1,pos.z});
			if (light < 14)
				checkNeighbour({pos.x,pos.y - 1,pos.z});
			if (light < 14)
				checkNeighbour({pos.x,pos.y,pos.z + 1});
			if (light < 14)
				checkNeighbour({pos.x,pos.y,pos.z - 1});

			light = std::max(light, 0);

			if (light > 1)
			{
				lightSystem.addLight(*this, pos, light);
			}
			else
			{
				auto b = getBlockSafe(pos.x, pos.y, pos.z);
				if (b)
				{
					b->setLightLevel(0);
				}
			}
		}

	}

	if (isLightEmitor(oldType) && !isLightEmitor(newType))
	{
		//remove light
		lightSystem.removeLight(*this, pos, currentNormalLightLevel);
	}
	else if (!isLightEmitor(oldType) && isLightEmitor(newType))
	{
		lightSystem.addLight(*this, pos, 15);
	}

}

void ChunkSystem::dropAllChunks(bool notifyServer)
{
	if (notifyServer)
	{
		Packet p = {};
		p.cid = getConnectionData().cid;
		p.header = headerClientDroppedAllChunks;

		sendPacket(getConnectionData().server,
			p, 0, 0, 1, channelPlayerPositions);
	}

	for (int i = 0; i < loadedChunks.size(); i++)
	{
		dropChunkAtIndexSafe(i);
	}
	created = 0;
}

void ChunkSystem::dropChunkAtIndexUnsafe(int index)
{
	cancelAsyncBake(loadedChunks[index]); // O1: its result, if a worker has it, is thrown away
	loadedChunks[index]->clearGpuData();
	delete loadedChunks[index];
	loadedChunks[index] = nullptr;

}

void ChunkSystem::dropChunkAtIndexSafe(int index)
{
	if (loadedChunks[index] != nullptr)
	{
		dropChunkAtIndexUnsafe(index);
	}
}


bool ChunkSystem::placeBlockByClient(glm::ivec3 pos, unsigned char inventorySlot,
	UndoQueue &undoQueue, glm::dvec3 playerPos,
	LightSystem &lightSystem, PlayerInventory &inventory, bool decreaseCounter, 
	int faceDirection, int topPartForSlabs, bool isOnWall,
	ClientEntityManager &clientEntityManager)
{
	Chunk *chunk = 0;
	std::vector<unsigned char> oldBlockData;
	auto b = getBlockAndData(pos, oldBlockData, chunk);
	
	auto item = inventory.getItemFromIndex(inventorySlot, 0);

	if (!item || !item->counter) { return 0; }

	if (b != nullptr)
	{

		//todo check mob colisions


		if (canBlockBePlaced(item->type, b->getType()))
		{

			Packet p = {};
			p.cid = getConnectionData().cid;
			p.header = headerPlaceBlock;

			Block block;
			block.setType(item->type);
			if (block.hasRotationFor365RotationTypeBlocks())
			{
				block.setRotationFor365RotationTypeBlocks(faceDirection);
			}
			else if (block.isSlabMesh())
			{
				block.setTopPartForSlabs(topPartForSlabs);
			}

			if (block.isWallMountedOrStangingBlock())
			{
				block.setRotatedOrStandingForWallOrStandingBlocks(isOnWall);
			}

			Packet_ClientPlaceBlock packetData = {};
			packetData.blockPos = pos;
			packetData.blockType = block.typeAndFlags;
			packetData.eventId = undoQueue.currentEventId;
			packetData.inventoryRevision = inventory.revisionNumber;
			packetData.inventorySlot = inventorySlot;

			sendPacket(getConnectionData().server, 
				p, (char *)&packetData, sizeof(packetData), 1,
				channelChunksAndBlocks);

			undoQueue.addPlaceBlockEvent(pos, *b, block, oldBlockData);

			// The type alone: with its flags (a torch on a wall) it matched
			// no light block and counted as opaque, so a placed wall torch
			// gave no light and took the light from its spot.
			changeBlockLightStuff(pos, b->getSkyLight(), b->getLight(), b->getType(),
				block.getType(), lightSystem);

			
			//add extra data to undo queue and also that data
			{
				std::vector<unsigned char> extraData;
				extraData = chunk->getExtraDataForThisPosAndRemoveIt(*b, modBlockToChunk(pos.x), pos.y, modBlockToChunk(pos.z));
				if (extraData.size())
				{
					undoQueue.addDataToLastBlockEvent(std::move(extraData));
				}
			}

			b->typeAndFlags = block.typeAndFlags;
			if (b->isOpaque() && !b->isLightEmitor()) { b->lightLevel = 0; }

			setChunkAndNeighboursFlagDirtyFromBlockPos(pos.x, pos.z);
			markChunkEditedFromBlockPos(pos.x, pos.z); // O1: baked in the frame

			if (decreaseCounter)
			{
				item->counter--;
				item->sanitize();
			};

			clientEntityManager.addBlockEntity(pos, b->getType());

			return true;
		}
		else
		{
			return false;
		}
	}
	
	return false;
}

bool ChunkSystem::placeBlockByClientForce(glm::ivec3 pos, Block block,
	UndoQueue &undoQue, LightSystem &lightSystem, ClientEntityManager &clientEntityManager)
{
	Chunk *chunk = 0;
	std::vector<unsigned char> oldBlockData;
	auto b = getBlockAndData(pos, oldBlockData, chunk);

	if (b != nullptr)
	{

		Packet p = {};
		p.cid = getConnectionData().cid;
		p.header = headerPlaceBlockForce;

		Packet_ClientPlaceBlockForce packetData = {};
		packetData.blockPos = pos;
		packetData.block = block;
		packetData.eventId = undoQue.currentEventId;

		sendPacket(getConnectionData().server,
			p, (char *)&packetData, sizeof(packetData), 1,
			channelChunksAndBlocks);

		undoQue.addPlaceBlockEvent(pos, *b, block, oldBlockData);


		//add extra data to undo queue and also that data
		{
			std::vector<unsigned char> extraData;
			extraData = chunk->getExtraDataForThisPosAndRemoveIt(*b, modBlockToChunk(pos.x), pos.y, modBlockToChunk(pos.z));
			if (extraData.size())
			{
				undoQue.addDataToLastBlockEvent(std::move(extraData));
			}
		}

		// The light changes from the block that was here: the new one's
		// copy carries no light of its own, and comparing it to itself
		// changed nothing (a placed torch gave no light).
		Block old = *b;
		*b = block;
		b->lightLevel = old.lightLevel;
		
		changeBlockLightStuff(pos, old.getSkyLight(), old.getLight(), old.getType(),
			block.getType(), lightSystem);
		
		if (b->isOpaque() && !b->isLightEmitor()) { b->lightLevel = 0; }


		setChunkAndNeighboursFlagDirtyFromBlockPos(pos.x, pos.z);
		markChunkEditedFromBlockPos(pos.x, pos.z); // O1: baked in the frame

		clientEntityManager.addBlockEntity(pos, b->getType());


		return true;
	}


	return false;
}


bool ChunkSystem::breakBlockByClient(glm::ivec3 pos, UndoQueue &undoQueue, 
	glm::dvec3 playerPos, LightSystem &lightSystem, ClientEntityManager &clientEntityManager)
{
	Chunk *chunk = 0;
	std::vector<unsigned char> oldBlockData;
	auto b = getBlockAndData(pos, oldBlockData, chunk);

	if (b != nullptr)
	{

		//todo check if the block can be breaked
		//if ()
		{

			Packet p = {};
			p.cid = getConnectionData().cid;
			p.header = headerBreakBlock;

			Packet_ClientBreakBlock packetData = {};
			packetData.blockPos = pos;
			packetData.eventId = undoQueue.currentEventId;

			sendPacket(getConnectionData().server,
				p, (char *)&packetData, sizeof(packetData), 1,
				channelChunksAndBlocks);

			Block airBlock;
			airBlock.setType(BlockTypes::air);
			undoQueue.addPlaceBlockEvent(pos, *b, airBlock, oldBlockData);

			changeBlockLightStuff(pos, b->getSkyLight(), b->getLight(), b->getType(),
				BlockTypes::air, lightSystem);

			//add extra data to undo queue and also that data
			{
				std::vector<unsigned char> extraData;
				extraData = chunk->getExtraDataForThisPosAndRemoveIt(*b, modBlockToChunk(pos.x), pos.y, modBlockToChunk(pos.z));
				if (extraData.size())
				{
					undoQueue.addDataToLastBlockEvent(std::move(extraData));
				}
			}
			
			glm::ivec3 posInChunk = glm::ivec3(modBlockToChunk(pos.x), pos.y, modBlockToChunk(pos.z));
			chunk->removeBlockDataFromThisPos(*b, posInChunk.x, posInChunk.y, posInChunk.z);
			clientEntityManager.removeBlockEntity({pos.x, pos.y, pos.z}, b->getType());
			
			b->setType(BlockTypes::air);
			b->colorAndOtherFlags = 0;

			setChunkAndNeighboursFlagDirtyFromBlockPos(pos.x, pos.z);
			markChunkEditedFromBlockPos(pos.x, pos.z); // O1: baked in the frame

			return true;
		}
		//else
		//{
		//	return false;
		//}

	}
	
	
	return false;
}

//this will do a placeBlockNoClient and also remove the undo queue
void ChunkSystem::placeBlockByServerAndRemoveFromUndoQueue(
	glm::ivec3 pos, Block block, LightSystem &lightSystem, InteractionData &playerInteraction
	, UndoQueue &undoQueue, ClientEntityManager &clientEntityManager, std::vector<unsigned char> *optionalData
)
{

	auto c = getChunkSafeFromBlockPos(pos.x, pos.z);

	if (c
		)
	{
		//process block placement
		placeBlockNoClient(pos, block, lightSystem, optionalData, playerInteraction, clientEntityManager);
	}
	else
	{
		//ignore message
	}

	//remove undo queue

	for (auto &e : undoQueue.events)
	{
		if ((e.type == UndoQueueEvent::iPlacedBlock
			|| e.type == UndoQueueEvent::changedBlockData)
			&& e.blockPos == pos)
		{
			e.type = UndoQueueEvent::doNothing;
		}
	}


}

void ChunkSystem::placeBlockNoClient(glm::ivec3 pos, Block block, LightSystem &lightSystem,
	std::vector<unsigned char> *optionalData, InteractionData &playerInteraction
	, ClientEntityManager &clientEntityManager)
{

	//this is forcely placed by server
	Chunk *chunk = 0;
	auto b = getBlockSafeAndChunk(pos.x, pos.y, pos.z, chunk);

	if (b != nullptr)
	{
		glm::ivec3 posInChunk = glm::ivec3(modBlockToChunk(pos.x), pos.y, modBlockToChunk(pos.z));
		chunk->removeBlockDataFromThisPos(*b, posInChunk.x, posInChunk.y, posInChunk.z);
		clientEntityManager.removeBlockEntity(pos, b->getType());

		// As above: the light changes from the block that was here, and the
		// server's copy of the new one carries no light (it wiped a placed
		// torch's light as the server confirmed it).
		Block old = *b;
		*b = block;
		b->lightLevel = old.lightLevel;
		clientEntityManager.addBlockEntity(pos, b->getType());


		changeBlockLightStuff(pos, old.getSkyLight(), old.getLight(), old.getType(), block.getType(), lightSystem);

		if (b->isOpaque() && !b->isLightEmitor()) { b->lightLevel = 0; }

		setChunkAndNeighboursFlagDirtyFromBlockPos(pos.x, pos.z);

		if (pos == playerInteraction.blockInteractionPosition)
		{
			playerInteraction = {};
		}

		//block data
		if (optionalData && optionalData->size())
		{
			if (block.getType() == BlockTypes::structureBase)
			{
				BaseBlock baseBlock;
				size_t _ = 0;
				if (baseBlock.readFromBuffer(optionalData->data(), optionalData->size(), _))
				{
					auto rez = chunk->blockData.getOrCreateBaseBlock(posInChunk.x, posInChunk.y, posInChunk.z);
					*rez = baseBlock;
				}
			}
			else if (isChest(block.getType()))
			{
				ChestBlock chestBlock;
				size_t _ = 0;
				if (chestBlock.readFromBuffer(optionalData->data(), optionalData->size(), _))
				{
					auto rez = chunk->blockData.getOrCreateChestBlock(posInChunk.x, posInChunk.y, posInChunk.z);
					*rez = chestBlock;
				}

			}

		}
	}
}
