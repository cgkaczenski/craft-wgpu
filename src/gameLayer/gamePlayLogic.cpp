#include <frameTrace.h>
#include <gameplay/impact.h>
#include <rendering/debris.h>
#include <rendering/snowCover.h>
#include <rendering/postModifiers.h>
#include "gamePlayLogic.h"
#include "rendering/camera.h"
#include "platformInput.h"
#include "errorReporting.h"
#include "rendering/renderer.h"
#include "chunkSystem.h"
#include "threadStuff.h"
#include <thread>
#include <ctime>
#include "multyPlayer/server.h"
#include "multyPlayer/createConnection.h"
#include <enet/enet.h>
#include "rendering/UiEngine.h"
#include "glui/glui.h"
#include <platformTools.h>
#if REMOVE_IMGUI == 0
#include <imgui.h>
#endif
#include <iostream>
#include "multyPlayer/undoQueue.h"
#include <lightSystem.h>
#include <structure.h>
#include <safeSave.h>
#include <multiPlot.h>
#include <profiler.h>
#include <thread>
#include <gameplay/physics.h>
#include <gameplay/entityManagerClient.h>
#include <gameplay/items.h>
#include <gameplay/crafting.h>
#include <rendering/renderSettings.h>
#include <audioEngine.h>
#include <gameplay/mapEngine.h>
#include <gameplay/battleUI.h>
#include <gameplay/food.h>
#include <cameraShaker.h>
#include <blockUpdates.h>
#include <climits>
#include "rendering/wgpuWorld.h"
#include "wgpuWindow.h"
#include "grassBench.h"
#include "rendering/colorCorrection.h"
#include <filesystem>
#include <fstream>
#include <ctime>
#include <gameplay/weather.h>
#include <biome.h>
#include <gameplay/precipitation.h>
#include <metrics.h>
#include <rendering/crt.h>

struct GameData
{
	Camera c;
	ChunkSystem chunkSystem;
	bool escapePressed = 0;
	bool showLightLevels = 0;
	UndoQueue undoQueue;
	LightSystem lightSystem;
	int skyLightIntensity = 15;


	Profiler gameplayFrameProfiler;
	CameraShaker cameraShaker;

	MapEngine mapEngine;
	bool isInsideMapView = 0;
	bool isInsideChat = 0;
	char chatBuffer[250] = {};
	int chatBufferPosition = 0;
	std::deque<std::string> chat;
	float chatStayOnTimer = 0;

	//debug stuff
	glm::ivec3 point = {};
	glm::ivec3 pointSize = {};
	glm::dvec3 entityTest = {-4, 113, 3};
	bool renderBox = 1;
	bool renderPlayerPos = 0;
	bool renderColliders = 0;
	
	bool colidable = 1;

	ClientEntityManager entityManager;
	std::unordered_map<std::uint64_t, PlayerConnectionData> playersConnectionData;

	std::uint64_t serverTimer = 0; //this is in MS 
	float serverTimerCounter = 0;

	Player lastSendPlayerData = {};

	int currentItemSelected = 0;
	
	InteractionData interaction;
	unsigned char currentBlockInteractionRevisionNumber = 0;

	AdaptiveExposure adaptiveExposure;

	bool insideInventoryMenu = 0;
	int currentInventoryTab = 0;
	bool justDamaged = 0;

	struct
	{
		bool breaking = 0;
		glm::ivec3 pos = {};
		float timer = 0;
		float totalTime = 0;
		int tool = 0;
	}currentBlockBreaking;

	std::string currentSkinName = "";
	gl2d::Texture currentSkinTexture = {};
	std::uint64_t currentSkinTextureId = 0;
	BattleUI battleUI;
	 
	BoneTransform playerFOVHandTransform{
		glm::vec3{glm::radians(120.f),0.f,0.f},
		glm::vec3{0.2,-2.0,-0.5}
	};

	bool handHit = 0;
	bool killed = 0;

	//water drops blur
	bool lastFrameInWater = 0;

	int craftingSlider = 0;
	bool showUI = 1;
	// The debug info in the top left (Command+F3 toggles it; on to start,
	// unless OURCRAFT_DEBUG_INFO=0).
	bool showDebugInfo = 1;

	std::minstd_rand rng;

	void clearData()
	{
		for (auto &c : playersConnectionData)
		{
			c.second.cleanup();
		}

		*this = GameData{};
	}

}gameData;

ThreadPool threadPoolForChunkBaking;


void loadCurrentSkin()
{

	if (gameData.currentSkinTexture.id)
	{
		gameData.currentSkinTexture.cleanup();
	}

	gameData.currentSkinName = getSkinName();
	if (gameData.currentSkinName == "")
	{

	}
	else
	{
		gameData.currentSkinTexture 
			= loadPlayerSkin((RESOURCES_PATH "skins/" + gameData.currentSkinName + ".png").c_str());
	}

	if (!gameData.currentSkinTexture.id)
	{
		gameData.currentSkinTexture
			= loadPlayerSkin(RESOURCES_PATH "assets/models/steve.png");
	}

	//todo repeating code

	gameData.currentSkinTextureId = std::uint64_t(gameData.currentSkinTexture.id);

	sendPlayerSkinPacket(getServer(), getConnectionData().cid, gameData.currentSkinTexture);

}

bool ShowOpenFileDialog(void *hwnd, char *filePath, unsigned int filePathSize, const char *initialDir,
	const char *filter)
{
#ifdef _WIN32
	// Initialize the OPENFILENAME structure
	OPENFILENAMEA ofn;
	ZeroMemory(&ofn, sizeof(ofn));

	// Zero out the file path buffer
	ZeroMemory((void*)filePath, filePathSize);


	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = (HWND)hwnd;
	ofn.lpstrFile = filePath;
	ofn.nMaxFile = filePathSize;
	ofn.lpstrInitialDir = initialDir;
	ofn.lpstrFilter = filter;
	ofn.nFilterIndex = 1;
	ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;

	// Show the file open dialog
	return GetOpenFileNameA(&ofn);
#else
	(void)hwnd;
	(void)filePath;
	(void)filePathSize;
	(void)initialDir;
	(void)filter;
	return false;
#endif
}


// Where bug snapshots go: bugSnapshots/ in the project (beside resources/).
static std::filesystem::path bugSnapshotFolder()
{
	return std::filesystem::path(RESOURCES_PATH).parent_path().parent_path() / "bugSnapshots";
}

// The view distance in effect, in chunks from the player: the setting, or
// OURCRAFT_VIEW_DISTANCE or the grass bench's preset (viewDistanceInEffect).
static int viewDistanceSetting() { return viewDistanceInEffect(); }

// Set when a world is joined and while a menu is open; the first frame of
// mouse look after it clears it, without turning.
static bool firstMouseFrameOfPlay = true;

bool initGameplay(ProgramData &programData, const char *c) //GAME STUFF!
{
	firstMouseFrameOfPlay = true;

	Packet_ReceiveCIDAndData playerData;

	if (!createConnection(playerData, c))
	{
		reportError("Problem joining server");
		return false;
	}

	gameData.clearData();
	snowCover::reset(); // another world: no snow or tracks from the last
	//threadPoolForChunkBaking.setThreadsNumber(2, bakeWorkerThread);
	gameData.c.position = glm::vec3(0, 65, 0);

	{
		const char *env = std::getenv("OURCRAFT_DEBUG_INFO");
		if (env && std::string(env) == "0") { gameData.showDebugInfo = false; }
	}

	gameData.entityManager.localPlayer.entity = playerData.entity;
	gameData.entityManager.localPlayer.entityId = playerData.yourPlayerEntityId;
	gameData.entityManager.localPlayer.otherPlayerSettings = playerData.otherSettings;
	gameData.currentItemSelected = std::clamp(playerData.hotbarSlot, 0, 8); // the saved slot

	// The camera looks where the player looked when they left (the server's
	// last spot, 2026-11-26). Camera::rotateCamera's view is (-sin yaw,
	// sin pitch, -cos yaw), pitch up positive.
	{
		const glm::vec3 look = gameData.entityManager.localPlayer.entity.getLookDirection();
		if (std::isfinite(look.x + look.y + look.z))
		{
			float yaw = std::atan2(-look.x, -look.z);
			if (yaw < 0) { yaw += 2.f * glm::pi<float>(); }
			gameData.c.yaw = yaw;
			gameData.c.pitch = std::asin(glm::clamp(look.y, -1.f, 1.f));
			gameData.c.rotateCamera({0, 0});
		}
	}

	gameData.rng.seed(time(0));

	//todo restant timer here ...
	//playerData.timer;


	gameData.chunkSystem.init(viewDistanceSetting() * 2);


	loadCurrentSkin();

	//-5359
	//6348
	//todo clear history stuff here

	//gameData.inventory.heldInMouse = Item(BlockTypes::glass);


	//we started the game!
	AudioEngine::stopAllMusicAndSounds();

	AudioEngine::playRandomNightMusic();

	return true;
}

//todo: bug: use the same revision for inventory and block placement and also resend block pos or something

#if REMOVE_IMGUI == 0
// The debug windows float (debugWindowFlags: a docked ImGui window has no
// collapse button, and imgui.ini had them docked into one column), and a
// debug window lying over the client control's title bar, which holds the
// arrow that collapses it, moves to its right, yOffset down. A window put
// anywhere else stays where it is.
static_assert(debugWindowFlags == ImGuiWindowFlags_NoDocking, "gamePlayLogic.h's debugWindowFlags");
static ImVec2 clientControlWindowPos = {-1, -1};
static ImVec2 clientControlWindowSize = {0, 0};

void keepDebugWindowOffClientControl(float yOffset)
{
	if (clientControlWindowPos.x < 0) { return; }
	const ImVec2 pos = ImGui::GetWindowPos();
	const ImVec2 size = ImGui::GetWindowSize();
	const ImVec2 titleMin = clientControlWindowPos;
	const ImVec2 titleMax = {clientControlWindowPos.x + clientControlWindowSize.x,
		clientControlWindowPos.y + ImGui::GetFrameHeight()};
	const bool overTitle = pos.x < titleMax.x && pos.x + size.x > titleMin.x
		&& pos.y < titleMax.y && pos.y + size.y > titleMin.y;
	if (overTitle)
	{
		ImGui::SetWindowPos({clientControlWindowPos.x + clientControlWindowSize.x + 8,
			clientControlWindowPos.y + yOffset});
	}
}
#else
void keepDebugWindowOffClientControl(float yOffset) {}
#endif

void playSoundAndShakeForPlayerTakingDamage(float lifeLost)
{
	AudioEngine::playHurtSound();
	gameData.justDamaged = true;
	// Milestones G2 and G3: the hit's flash and blood, and more blood that
	// stays a while when a quarter of the life went at once.
	postModifiers::trigger(postModifiers::hit);
	if (lifeLost >= 0.25f) { postModifiers::trigger(postModifiers::heavyHit); }
}

void dealDamageToLocalPlayer(int damage)
{
	if (damage < 0) { return; }
	if (damage == 0) { AudioEngine::playHurtSound(); return; }
	damage = std::min(damage, SHRT_MAX - 10);

	auto &p = gameData.entityManager.localPlayer;

	Packet_ClientDamageLocally packetData;
	packetData.damage = damage;

	p.life.life -= damage;
	if (p.life.life <= 0) 
	{
		p.life.life = 0; //kill
		gameData.killed = true;

		sendPacket(getServer(), formatPacket(headerClientDamageLocallyAndDied),
			0, 0,
			true, channelChunksAndBlocks);
	}
	else
	{
		sendPacket(getServer(), formatPacket(headerClientDamageLocally),
			(char *)&packetData, sizeof(Packet_ClientDamageLocally),
			true, channelChunksAndBlocks);

		playSoundAndShakeForPlayerTakingDamage(p.life.maxLife > 0 ? damage / (float)p.life.maxLife : 0.f);
	}

}

void paintBlock(int color, Block &b, Chunk &c, glm::ivec3 pos, std::vector<unsigned char> data)
{
	Block oldBlock = b;
	b.setColor(color);
	c.setDirty(true);
	gameData.undoQueue.addPlaceBlockEvent(pos, oldBlock, b, data);
}

void exitInventoryMenu()
{

	if (gameData.interaction.blockInteractionType)
	{

		Packet_RecieveExitBlockInteraction packetData;
		packetData.revisionNumber = gameData.currentBlockInteractionRevisionNumber;

		sendPacket(getServer(), formatPacket(headerRecieveExitBlockInteraction),
			(char *)&packetData, sizeof(Packet_RecieveExitBlockInteraction),
			true, channelChunksAndBlocks);
	}

	gameData.interaction = {};

	gameData.insideInventoryMenu = false;

}



bool gameplayFrame(float deltaTime, int w, int h, ProgramData &programData)
{
	gameData.gameplayFrameProfiler.endSubProfile("swap chain and others");

	if (h != 0)
	{
		gameData.c.aspectRatio = (float)w / h;
	}

	auto &player = gameData.entityManager.localPlayer;

	// Milestone G2: the screen effects advance first, so anything this frame
	// can hold or trigger one.
	postModifiers::update(deltaTime);
	// Milestone G4: the debris of strikes falls and settles.
	debris::update(deltaTime, gameData.chunkSystem);
	impact::updateEnvironmentTest(deltaTime, gameData.c.position, gameData.c.viewDirection);

#pragma region server stuff
	{
		//todo when the server invalidates a block action it should also send you that block state back just
		//in case.
		gameData.gameplayFrameProfiler.startSubProfile("server messages"); frameTrace::begin(frameTrace::serverMessages);

		EventCounter validateEvent = 0;
		RevisionNumber inValidateRevision = 0;
		bool disconnect = 0;

		if (!gameData.undoQueue.events.empty())
		{
			auto time = gameData.undoQueue.events[0].createTime;

			//todo Request the server for a hard reset rather than a timeout?
			//todo set networking problem effect when this happens
			if ((getTimer() - time) > 20'000)
			{
				std::cout << "Client timeouted because of validate events!\n";
				return 0;
			}
		}

		bool shouldExitBlockInteraction = 0;
		bool respawned = 0;

		clientMessageLoop(validateEvent, inValidateRevision,
			from3DPointToBlock(gameData.c.position), gameData.chunkSystem.effectiveSquare(),
			gameData.entityManager, gameData.undoQueue,
			gameData.chunkSystem, gameData.lightSystem,
			gameData.serverTimer, disconnect,
			gameData.currentBlockInteractionRevisionNumber, shouldExitBlockInteraction,
			gameData.killed, respawned, gameData.chat, gameData.chatStayOnTimer,
			gameData.interaction, gameData.playersConnectionData);

		if (disconnect) { return 0; }

		if (respawned)
		{
			gameData.killed = false;
		}

		if (shouldExitBlockInteraction)
		{
			//exit block interaction
			gameData.interaction = {};
			gameData.insideInventoryMenu = 0;
		}

		if (validateEvent)
		{
			while (!gameData.undoQueue.events.empty())
			{
				if (validateEvent >= gameData.undoQueue.events[0].eventId.counter)
				{
					gameData.undoQueue.events.pop_front();
				}
				else
				{
					break;
				}
			}
		}

		//undo stuff
		if (inValidateRevision)
		{
			if (gameData.undoQueue.events.empty())
			{
				permaAssert(0); // undo queue is empty but I revieved an undo message.
			}

			RevisionNumber currentRevisionNumber = gameData.undoQueue.events[0].eventId.revision;
			for (auto &i : gameData.undoQueue.events)
			{
				if (i.eventId.revision != currentRevisionNumber)
				{
					permaAssert(0); // undo queue has inconsistent revisions
				}
			}

			if (inValidateRevision != gameData.undoQueue.currentEventId.revision)
			{
				permaAssert(0 && "inconsistency between the server's revision and mine"); //inconsistency between the server's revision and mine
			}

			for (int i = gameData.undoQueue.events.size() - 1; i >= 0; i--)
			{

				auto &e = gameData.undoQueue.events[i];

				if (e.type == UndoQueueEvent::iPlacedBlock)
				{

					gameData.chunkSystem.placeBlockNoClient(e.blockPos, e.originalBlock, gameData.lightSystem,
						&e.blockData, gameData.interaction, gameData.entityManager);

					if (e.blockPos == gameData.currentBlockBreaking.pos)
					{
						gameData.currentBlockBreaking = {};
					}

				}
				else if (e.type == UndoQueueEvent::iDroppedItemFromInventory)
				{
					gameData.entityManager.removeDroppedItem(e.entityId);
				}
				else if (e.type == UndoQueueEvent::changedBlockData)
				{

					if (e.originalBlock.getType() == BlockTypes::structureBase)
					{

						BaseBlock block;
						size_t _ = 0;
						if (block.readFromBuffer(e.blockData.data(), e.blockData.size(), _))
						{

							auto *c = gameData.chunkSystem.getChunkSafeFromBlockPos(e.blockPos.x, e.blockPos.z);

							if (c)
							{

								auto blockData = c->blockData.getBaseBlock(modBlockToChunk(e.blockPos.x), e.blockPos.y,
									modBlockToChunk(e.blockPos.z));

								if (blockData)
								{
									*blockData = block;
								}

							}

						}

					}
					else if (isChest(e.originalBlock.getType()))
					{

						ChestBlock block;
						size_t _ = 0;
						if (block.readFromBuffer(e.blockData.data(), e.blockData.size(), _))
						{
							auto *c = gameData.chunkSystem.getChunkSafeFromBlockPos(e.blockPos.x, e.blockPos.z);

							if (c)
							{
								auto blockData = c->blockData.getChestBlock(modBlockToChunk(e.blockPos.x), e.blockPos.y,
									modBlockToChunk(e.blockPos.z));

								if (blockData)
								{
									*blockData = block;
								}

							}
						}


					}




				}


			}

			gameData.undoQueue.events.clear();

			gameData.undoQueue.currentEventId.revision++;
		}

		//player sends updates to server
		{

			static float timer = 0.020;

			///todo a common method to check if data was modified
			if (gameData.entityManager.localPlayer.entity != gameData.lastSendPlayerData)
			{
				timer -= deltaTime;
			}
			else
			{
				timer -= deltaTime * 0.1f;
			}

			if (timer <= 0)
			{
				timer = 0.020;
				//timer = 0.316;

				Packer_SendPlayerData data;
				data.timer = gameData.serverTimer;

				//todo SET THIS ALSO SOMEWHERE ELSE LOL!!!!
				gameData.entityManager.localPlayer.entity.chunkDistance = gameData.chunkSystem.effectiveSquare();
				data.playerData = gameData.entityManager.localPlayer.entity;
				data.hotbarSlot = gameData.currentItemSelected;

				sendPacket(getServer(),
					formatPacket(headerSendPlayerData), (char *)&data, sizeof(data), 0,
					channelPlayerPositions);

				gameData.lastSendPlayerData = gameData.entityManager.localPlayer.entity;
			}



		}

		frameTrace::end(frameTrace::serverMessages); gameData.gameplayFrameProfiler.endSubProfile("server messages");
	}
#pragma endregion

#pragma region timer
	{
		gameData.serverTimerCounter += deltaTime;
		while (gameData.serverTimerCounter > 0.001)
		{
			gameData.serverTimerCounter -= 0.001;
			gameData.serverTimer++;
		}
		//std::cout << gameData.serverTimer << "\n";
	}
#pragma endregion

#pragma region music

	if (!AudioEngine::isMusicPlaying())
	{
		AudioEngine::playRandomNightMusic();
	}

#pragma endregion


#pragma region reload skin

	if (gameData.currentSkinName != getSkinName())
	{
		loadCurrentSkin();
		//todo signal to others
	}

#pragma endregion


#pragma region input



	// F6 (fn+F6 on a Mac): the color correction panel, which frees the mouse.
	colorCorrection::handleKeys();
	// F5 (fn+F5 on a Mac): the Grass bench panel, which frees the mouse too.
	grassBench::handlePanelKey();

	bool stopMainInput = gameData.escapePressed || gameData.killed || gameData.insideInventoryMenu ||
		gameData.isInsideMapView || gameData.isInsideChat || gameData.interaction.blockInteractionType != 0
		|| colorCorrection::panelOpen() || grassBench::panelOpen();

	static float moveSpeed = 7.f;
	float isPlayerMovingSpeed = 0;


	if (player.otherPlayerSettings.gameMode == OtherPlayerSettings::SURVIVAL)
	{
		player.entity.fly = 0;
	}

	if (gameData.killed)
	{
		gameData.insideInventoryMenu = false;
		gameData.interaction = {};
	}

	// F9 (fn+F9 on a Mac): the ImGui debug windows on and off. Saved with
	// the render settings, which also have the switch (Settings).
	if (platform::isKeyReleased(platform::Button::F9))
	{
		getShadingSettings().debugMenus = !getShadingSettings().debugMenus;
	}

	if (platform::isKeyReleased(platform::Button::F10))
	{
		gameData.showUI = !gameData.showUI;
	}

	// Command+F3 (or Ctrl+F3): the debug info on and off. On a Mac whose
	// top row is media keys, F3 needs fn as well.
	if (platform::isKeyPressedOn(platform::Button::F3)
		&& (platform::isKeyHeld(platform::Button::Super) || platform::isKeyHeld(platform::Button::LeftCtrl)))
	{
		gameData.showDebugInfo = !gameData.showDebugInfo;
	}

	if (!stopMainInput || gameData.insideInventoryMenu)
		if (platform::isKeyReleased(platform::Button::E))
		{
			if (gameData.insideInventoryMenu)
			{
				exitInventoryMenu();
			}
			else
			{
				gameData.insideInventoryMenu = true;
				gameData.interaction = {};
			}
		}

	//inventory and menu stuff

	gameData.c.fovRadians = glm::radians(70.f);

	// While a menu is open (the inventory, chat, the map, Escape) the camera
	// doesn't follow the cursor, which moves freely. The first frame back
	// only takes the cursor's position, as the first frame of play does, so
	// closing the inventory doesn't swing the view by the cursor's distance
	// from the window's middle (hardertodos: "camera move when exiting
	// inventory", 2026-11-26).
	if (stopMainInput) { firstMouseFrameOfPlay = true; }

	glm::vec3 movementForCameraShake = {};
	if (!stopMainInput)
	{

		if (platform::isKeyHeld(platform::Button::C))
		{
			gameData.c.fovRadians = glm::radians(30.f);
		}

		//move
		{
			auto prelucrateControllerMovement = [&](float x, float y)
			{
				auto rez = glm::vec2(x, y);
				float len = glm::length(rez);

				if (len <= 0.1) { return glm::vec2(); }

				rez /= len;
				len -= 0.1;
				len /= 0.8;
				if (len > 1.f) { len = 1; }
				rez *= len;

				return rez;
			};

			auto prelucrateControllerMovementPower = [&](float x, float y)
			{
				return prelucrateControllerMovement(x * std::abs(x), y * std::abs(y));
			};

			glm::vec3 moveDir = {};
			if (platform::isKeyHeld(platform::Button::Up)
				|| platform::isKeyHeld(platform::Button::W)
				|| platform::getControllerButtons().buttons[platform::ControllerButtons::Up].held
				)
			{
				moveDir.z -= 1;
			}
			if (platform::isKeyHeld(platform::Button::Down)
				|| platform::isKeyHeld(platform::Button::S)
				|| platform::getControllerButtons().buttons[platform::ControllerButtons::Down].held
				)
			{
				moveDir.z += 1;
			}
			if (platform::isKeyHeld(platform::Button::Left)
				|| platform::isKeyHeld(platform::Button::A)
				|| platform::getControllerButtons().buttons[platform::ControllerButtons::Left].held
				)
			{
				moveDir.x -= 1;

			}
			if (platform::isKeyHeld(platform::Button::Right)
				|| platform::isKeyHeld(platform::Button::D)
				|| platform::getControllerButtons().buttons[platform::ControllerButtons::Right].held
				)
			{
				moveDir.x += 1;
			}

			if (player.entity.fly)
			{
				if (platform::isKeyHeld(platform::Button::LeftShift)
					
					)
				{
					moveDir.y -= 1;
				}
				if (platform::isKeyHeld(platform::Button::Space)
					|| platform::getControllerButtons().buttons[platform::ControllerButtons::Rthumb].held
					)
				{
					moveDir.y += 1;
				}
			}
			else
			{
				if (platform::isKeyPressedOn(platform::Button::Space)
					|| platform::getControllerButtons().buttons[platform::ControllerButtons::Rthumb].held
					)
				{
					gameData.entityManager.localPlayer.entity.jump();
				}

				// Swimming: in water the jump key, held, swims up (harder
				// against a bank, enough to climb out onto it) and the
				// sneak key dives. Player::update's buoyancy does the rest.
				auto &swimmer = gameData.entityManager.localPlayer.entity;
				auto waterAt = [&](int x, int y, int z) -> int
				{
					Block *b = gameData.chunkSystem.getBlockSafe(x, y, z);
					if (!b || b->getType() != BlockTypes::water) { return -1; }
					return b->getWaterFalling() ? 0 : (int)b->getWaterLevel();
				};
				const float bodyHeight = swimmer.getColliderSize().y;
				double surface = 0;
				if (waterSurfaceAround(swimmer.position, bodyHeight, waterAt, surface))
				{
					const float under = glm::clamp((float)((surface - swimmer.position.y) / bodyHeight), 0.f, 1.f);
					if (platform::isKeyHeld(platform::Button::Space)
						|| platform::getControllerButtons().buttons[platform::ControllerButtons::Rthumb].held)
					{
						const bool againstBank = swimmer.forces.colidesFrontBack() || swimmer.forces.colidesLeftRight();
						swimmer.forces.acceleration.y += (SWIM_UP + (againstBank ? SWIM_OUT : 0.f))
							* glm::min(1.f, under / 0.25f);
					}
					if (platform::isKeyHeld(platform::Button::LeftShift))
					{
						swimmer.forces.acceleration.y -= SWIM_DOWN * under;
					}
				}
			}

			//apply controller move
			glm::vec2 controllerMove = prelucrateControllerMovement(platform::getControllerButtons().LStick.x, 
				platform::getControllerButtons().LStick.y);
			moveDir.x += controllerMove.x;
			moveDir.z += controllerMove.y;

			{
				float l = glm::length(glm::vec2(moveDir.x, moveDir.z));
				if (l != 0)
				{
					moveDir.x /= l;
					moveDir.z /= l;
				}

				float speed = moveSpeed;
				moveDir *= speed;
			}

			static float jumpTimer = 0;
			if (platform::isKeyPressedOn(platform::Button::Space)
				|| platform::getControllerButtons().buttons[platform::ControllerButtons::Rthumb].pressed)
			{
				if (player.otherPlayerSettings.gameMode == OtherPlayerSettings::CREATIVE)
				{
					if (jumpTimer > 0)
					{
						gameData.entityManager.localPlayer.entity.fly =
							!gameData.entityManager.localPlayer.entity.fly;

						gameData.entityManager.localPlayer.entity.forces = {};
					}
					else
					{
						jumpTimer = 0.2;
					}
				}
			}
			jumpTimer -= deltaTime;
			jumpTimer = std::max(jumpTimer, 0.f);

			if (player.entity.fly)
			{
				gameData.entityManager.localPlayer.entity.flyFPS(moveDir * deltaTime, gameData.c.viewDirection);
			}
			else
			{
				gameData.entityManager.localPlayer.entity.moveFPS(moveDir, gameData.c.viewDirection, deltaTime);
			}

			//gameData.c.moveFPS(moveDir);

			setBodyAndLookOrientation(gameData.entityManager.localPlayer.entity.bodyOrientation,
				gameData.entityManager.localPlayer.entity.lookDirectionAnimation, moveDir, gameData.c.viewDirection);

			//gameData.entityManager.localPlayer.bodyOrientation = 
			//gameData.entityManager.localPlayer.lookDirection = 

			bool rotate = !gameData.escapePressed;
			// The first frame of play only takes the cursor's position: the
			// camera's last one starts at 0,0, so a turn now would swing the
			// view by however far the cursor is from the window's corner, and
			// lose the look the player joined with (2026-11-26).
			gameData.c.rotateFPS(platform::getRelMousePositionExact(), 0.22f * 0.02f,
				rotate && !firstMouseFrameOfPlay);
			firstMouseFrameOfPlay = false;

			if (rotate) //controller
			{
				gameData.c.rotateFPSController(
					-prelucrateControllerMovementPower(platform::getControllerButtons().RStick.x, platform::getControllerButtons().RStick.y),
					11.0f * deltaTime
				);
			}

			// OURCRAFT_LOOK="yaw,pitch" (degrees, as the debug info prints
			// them: yaw 0 toward -Z, 90 toward -X; pitch up positive) holds the
			// camera there for the first 60 frames of play, past the turn the
			// cursor's first position gives; in a scripted run (OURCRAFT_INPUT)
			// for all of it, so the real mouse can't turn it and a screenshot
			// repeats a view exactly. OURCRAFT_LOOK_TURN=<degrees a frame>
			// turns it steadily from there (yaw), a mouse turn that repeats.
			// OURCRAFT_LOOK_FROM="yaw,pitch,frame,frames" (2026-11-25) holds
			// that view instead until play frame <frame>, then snaps to
			// OURCRAFT_LOOK's over <frames> frames (eased in and out, as a
			// hand flicks the mouse). Play frames start once the world is
			// in, about level with WGPU_SCREENSHOT_FRAME's count; the
			// run prints "look snap: done at play frame N".
			{
				static const char *look = std::getenv("OURCRAFT_LOOK");
				static const bool scripted = std::getenv("OURCRAFT_INPUT") != nullptr;
				static const float turn = []()
				{
					const char *env = std::getenv("OURCRAFT_LOOK_TURN");
					return env ? (float)std::atof(env) : 0.f;
				}();
				static float from[4] = {};
				static const bool snaps = []()
				{
					const char *env = std::getenv("OURCRAFT_LOOK_FROM");
					return env && std::sscanf(env, "%f,%f,%f,%f", &from[0], &from[1], &from[2], &from[3]) == 4;
				}();
				static int lookFrames = 0;
				float yaw = 0, pitch = 0;
				if (look && (scripted || lookFrames < 60) && std::sscanf(look, "%f,%f", &yaw, &pitch) == 2)
				{
					if (snaps)
					{
						const float t = glm::smoothstep(0.f, 1.f,
							glm::clamp(((float)lookFrames - from[2]) / std::max(from[3], 1.f), 0.f, 1.f));
						yaw = glm::mix(from[0], yaw, t);
						pitch = glm::mix(from[1], pitch, t);
						if (lookFrames == (int)(from[2] + std::max(from[3], 1.f)))
						{
							std::printf("look snap: done at play frame %d\n", lookFrames);
						}
					}
					yaw += turn * (float)lookFrames;
					lookFrames++;
					gameData.c.yaw = glm::radians(yaw);
					gameData.c.pitch = glm::radians(pitch);
					gameData.c.rotateCamera({0, 0});
				}
			}

			if (!gameData.escapePressed)
			{
				platform::setRelMousePosition(w / 2, h / 2);
				gameData.c.lastMousePos = {w / 2, h / 2};
			}

			if (glm::length(glm::vec2{moveDir.x, moveDir.z}))
			{
				isPlayerMovingSpeed = 1;
			}

			movementForCameraShake = moveDir;
		}


		//keyPad
		{

			for (int i = 0; i < 9; i++)
			{
				if (platform::isKeyPressedOn(platform::Button::NR1 + i))
				{
					if (gameData.currentItemSelected != i)
					{
						AudioEngine::playSound(AudioEngine::sounds::uiSlider, UI_SOUND_VOLUME);
					}

					gameData.currentItemSelected = i;


				}
			}

			auto scroll = platform::getScroll();
			if (scroll < -0.5 || platform::getControllerButtons().buttons[platform::ControllerButtons::RBumper].pressed)
			{
				if (gameData.currentItemSelected < 8)
				{
					AudioEngine::playSound(AudioEngine::sounds::uiSlider, UI_SOUND_VOLUME);
					gameData.currentItemSelected++;
				}

			}
			else if (scroll > 0.5 || platform::getControllerButtons().buttons[platform::ControllerButtons::LBumper].pressed)
			{
				if (gameData.currentItemSelected > 0)
				{
					AudioEngine::playSound(AudioEngine::sounds::uiSlider, UI_SOUND_VOLUME);
					gameData.currentItemSelected--;
				}
			}

			gameData.currentItemSelected = std::clamp(gameData.currentItemSelected, 0, 8);

		}


	#pragma region drop items

		if (platform::isKeyPressedOn(platform::Button::Q))
		{
			gameData.entityManager.dropItemByClient(
				gameData.entityManager.localPlayer.entity.position,
				gameData.currentItemSelected, gameData.undoQueue, gameData.c.viewDirection * 5.f,
				gameData.serverTimer, player.inventory, !platform::isKeyHeld(platform::Button::LeftCtrl));

			gameData.currentBlockBreaking = {};
		}

	#pragma endregion
	}



#pragma endregion

#pragma region reload shaders
	{

		if (checkIfShadingSettingsChangedForShaderReloads() ||
			(!stopMainInput && platform::isKeyPressedOn(platform::Button::R)))
		//if(!stopMainInput && platform::isKeyPressedOn(platform::Button::R))
		{

			programData.renderer.reloadShaders();

		}


	}
#pragma endregion



#pragma region block collisions and entity updates!
	{
		auto playerPosLastFrame = player.entity.lastPosition;

		auto chunkGetter = [](glm::ivec2 pos) -> ChunkData*
		{
			auto c = gameData.chunkSystem.getChunkSafeFromChunkPos(pos.x, pos.y);
			if (c)
			{
				return &c->data;
			}
			else
			{
				return nullptr;
			}
		};

		
		// Without its chunk the player has nothing to stand on and would fall
		// through the world: after a /tp, or while joining. They wait in place.
		const glm::ivec3 playerBlock = from3DPointToBlock(player.entity.position);
		ChunkData *playerChunk = chunkGetter(fromBlockPosToChunkPos(playerBlock.x, playerBlock.z));

		// A /tp with no height: on top of the column, ground or water.
		if (playerChunk && clientTeleportFindsGround())
		{
			const glm::ivec3 inChunk = fromBlockPosToBlockPosInChunk(playerBlock);
			// Feet on the top face of the highest block (block y's top is y + 0.5).
			double top = CHUNK_HEIGHT;
			for (int y = CHUNK_HEIGHT - 1; y >= 0; y--)
			{
				auto &b = playerChunk->unsafeGet(inChunk.x, y, inChunk.z);
				if (b.isColidable() || b.getType() == BlockTypes::water) { top = y + 0.5; break; }
			}
			player.entity.position.y = top;
			player.entity.lastPosition = player.entity.position;
			player.entity.forces = {};
			clientTeleportFindsGround() = false;
		}

		if (gameData.killed || (!playerChunk && gameData.colidable))
		{
			gameData.entityManager.localPlayer.entity.forces = {};
			gameData.entityManager.localPlayer.entity.updatePositions();
		}
		else
		{

			if (gameData.colidable)
			{
				auto forcesBackup = gameData.entityManager.localPlayer.entity.forces.velocity;

				gameData.entityManager.localPlayer.entity.update(deltaTime, chunkGetter);

				if (gameData.entityManager.localPlayer.entity.forces.colidesBottom())
				{
					gameData.entityManager.localPlayer.entity.fly = false;
				}

				auto newForces = gameData.entityManager.localPlayer.entity.forces.velocity;

				//todo no spawn damage!!!!
				{
					//fall damage
					float rez = glm::length(forcesBackup) - glm::length(newForces);

					//if (rez > 0.2)
					//{
					//	std::cout << "rez: " << rez << "\n";
					//}

					//auto b = 
					auto blockPos = from3DPointToBlock(player.entity.position - glm::dvec3(0, 0.1, 0));
					auto block = gameData.chunkSystem.getBlockSafe(blockPos.x, blockPos.y, blockPos.z);
					int sound = 0;
					if (block)
					{
						sound = getSoundForBlockStepping(block->getType());
					}

					if (rez > 17)
					{
						//high impact
						AudioEngine::playSound(AudioEngine::fallHigh, FALL_SOUND_VOLUME);

						if (sound)
						{
							AudioEngine::playSound(sound, 1);
						}
					}
					if (rez > 14)
					{
						//medium impact
						AudioEngine::playSound(AudioEngine::fallMedium, FALL_SOUND_VOLUME);

						if (sound)
						{
							AudioEngine::playSound(sound, 1);
						}
					}else
					if (rez > 10)
					{
						//low impact
						AudioEngine::playSound(AudioEngine::fallLow, FALL_SOUND_VOLUME);

						if (sound)
						{
							AudioEngine::playSound(sound, 1);
						}
					}
					else if (rez > 8)
					{
						if (sound)
						{
							AudioEngine::playSound(sound, 1);
						}
					}


					if (player.otherPlayerSettings.gameMode ==
						OtherPlayerSettings::SURVIVAL && rez > 13.2)
					{
						int fallDamage = (rez - 12.2);
						fallDamage *= 10;
						//std::cout << "fallDamage: " << fallDamage << "\n";

						dealDamageToLocalPlayer(fallDamage);
					}
				};

			}
			else
			{
				gameData.entityManager.localPlayer.entity.updateForces(deltaTime, !player.entity.fly);

				gameData.entityManager.localPlayer.entity.updatePositions();
			}
		}

		// OURCRAFT_WALK="x0,y0,z0,x1,y1,z1,frame,frames" (2026-11-25): from
		// play frame <frame> the player's feet go from the first point to
		// the second in <frames> frames, back again in as many, and so on,
		// hovering (no gravity, no collisions): a walk that repeats exactly,
		// frame by frame. Play frames count as OURCRAFT_LOOK_FROM's do.
		{
			static double walk[8] = {};
			static const bool walks = []()
			{
				const char *env = std::getenv("OURCRAFT_WALK");
				return env && std::sscanf(env, "%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", &walk[0], &walk[1], &walk[2],
					&walk[3], &walk[4], &walk[5], &walk[6], &walk[7]) == 8;
			}();
			static int walkFrames = 0;
			if (walks && walkFrames++ >= (int)walk[6])
			{
				const double legs = (double)(walkFrames - 1 - (int)walk[6]) / std::max(walk[7], 1.0);
				const double along = std::fmod(legs, 2.0);
				const double t = along < 1.0 ? along : 2.0 - along;
				auto &entity = gameData.entityManager.localPlayer.entity;
				entity.position = glm::mix(glm::dvec3(walk[0], walk[1], walk[2]), glm::dvec3(walk[3], walk[4], walk[5]), t);
				entity.lastPosition = entity.position;
				entity.forces = {};
			}
		}

		// The grass bench's bookmark: the player put there and the camera
		// turned that way every frame while it holds.
		{
			glm::dvec3 eye = {};
			float yaw = 0, pitch = 0;
			if (grassBench::heldCamera(eye, yaw, pitch))
			{
				auto &entity = gameData.entityManager.localPlayer.entity;
				entity.position = eye - glm::dvec3(0, 1.5, 0);
				entity.lastPosition = entity.position;
				entity.forces = {};
				gameData.c.yaw = glm::radians(yaw);
				gameData.c.pitch = glm::radians(pitch);
				gameData.c.rotateCamera({0, 0});
			}
		}

		gameData.c.position = gameData.entityManager.localPlayer.entity.position
			+ glm::dvec3(0,1.5,0);


		gameData.entityManager.doAllUpdates(deltaTime, chunkGetter, gameData.serverTimer);


		gameData.cameraShaker.updateCameraShake(deltaTime, movementForCameraShake, 
			glm::vec3(player.entity.position - playerPosLastFrame) * deltaTime,
			gameData.justDamaged);


		gameData.cameraShaker.applyCameraShake(gameData.c);


	}
#pragma endregion


#pragma region blockNieghbourChangeUpdate

	auto computeNeighbourChangeUpdateOneBLock = [&](Block &in, 
		int x, int y, int z)
	{

		if (hasBlockNeighbourChangeUpdate(in.getType()))
		{
			
			auto up = gameData.chunkSystem.getBlockSafe(x, y + 1, z);
			auto down = gameData.chunkSystem.getBlockSafe(x, y - 1, z);
			auto left = gameData.chunkSystem.getBlockSafe(x-1, y, z);
			auto right = gameData.chunkSystem.getBlockSafe(x+1, y, z);
			auto front = gameData.chunkSystem.getBlockSafe(x, y, z + 1);
			auto back = gameData.chunkSystem.getBlockSafe(x, y, z - 1);


			auto rez = blockNieghbourChangeUpdate(in,
				front ? std::optional<Block>(*front) : std::nullopt,
				back ? std::optional<Block>(*back) : std::nullopt,
				up ? std::optional<Block>(*up) : std::nullopt,
				down ? std::optional<Block>(*down) : std::nullopt,
				left ? std::optional<Block>(*left) : std::nullopt,
				right ? std::optional<Block>(*right) : std::nullopt);
			
			if (rez.newBlockType.typeAndFlags != in.typeAndFlags)
			{

				//todo drop block
				if (rez.shouldDropCurrentBlock)
				{

				}
				
				std::cout << "Yes!\n";

				gameData.chunkSystem.placeBlockNoClient({x,y,z}, rez.newBlockType, gameData.lightSystem, 0, 
					gameData.interaction, gameData.entityManager);


			}



		}



	};

	auto computeNeighbourChangeUpdate = [&](
		int x, int y, int z)
	{
		auto up = gameData.chunkSystem.getBlockSafe(x, y + 1, z);
		auto down = gameData.chunkSystem.getBlockSafe(x, y - 1, z);
		auto left = gameData.chunkSystem.getBlockSafe(x - 1, y, z);
		auto right = gameData.chunkSystem.getBlockSafe(x + 1, y, z);
		auto front = gameData.chunkSystem.getBlockSafe(x, y, z + 1);
		auto back = gameData.chunkSystem.getBlockSafe(x, y, z - 1);

		if (up) { computeNeighbourChangeUpdateOneBLock(*up, x, y + 1, z); }
		if (down) { computeNeighbourChangeUpdateOneBLock(*down, x, y - 1, z); }
		if (left) { computeNeighbourChangeUpdateOneBLock(*left, x - 1, y, z); }
		if (right) { computeNeighbourChangeUpdateOneBLock(*right, x + 1, y, z); }
		if (front) { computeNeighbourChangeUpdateOneBLock(*front, x, y, z + 1); }
		if (back) { computeNeighbourChangeUpdateOneBLock(*back, x, y, z - 1); }

	};

#pragma endregion




#pragma region place blocks

	glm::ivec3 rayCastPos = {};
	std::optional<glm::ivec3> blockToPlace = std::nullopt;
	glm::dvec3 cameraRayPos = gameData.c.position;
	Block *raycastBlock = 0;
	glm::uint64 targetedEntity = 0;
	float entityHitDistance = 0;
	float raycastDist = 0;
	bool topPartForSlabs = 0;

	int facingDirection = gameData.c.getViewDirectionRotation();
	//std::cout << facingDirection << "\n";

	if (!stopMainInput)
	{

		if (platform::isLMouseHeld() || platform::isRMousePressed())
		{
			gameData.handHit = true;
		}

		constexpr static float TARGET_DIST = 20;
		float dist = TARGET_DIST;


		raycastBlock = gameData.chunkSystem.rayCast(cameraRayPos, gameData.c.viewDirection,
			rayCastPos, TARGET_DIST, blockToPlace, raycastDist);

		if (raycastBlock)
		{

			glm::dvec3 intersectPos = {};
			float intersectDist = 0;
			int intersectFace = 0;

			if (lineIntersectBoxGetPos(cameraRayPos, gameData.c.viewDirection, glm::dvec3(rayCastPos) -
				glm::dvec3(0, 0.5, 0), glm::dvec3(1.f), intersectPos, intersectDist, intersectFace))
			{

				//const char * names[] = {"front", "back", "top", "bottom", "left", "right"};
				//std::cout << names[intersectFace] << "\n";

				//top
				if (intersectFace == 2)
				{
					topPartForSlabs = 0;
				}
				else if (intersectFace == 3) //bottom
				{
					topPartForSlabs = 1;
				}
				else if (intersectPos.y - int(intersectPos.y) < 0.5)
				{
					topPartForSlabs = 1;
				}else
				{
					topPartForSlabs = 0;
				}
				//std::cout << (topPartForSlabs ? "top\n" : "bottom\n");

			}




			dist = raycastDist - 0.1;
		}

		//current selected item
		auto &item = player.inventory.items[gameData.currentItemSelected];
		auto weaponStats = item.getWeaponStats();

		targetedEntity = gameData.entityManager.intersectAllAttackableEntities(cameraRayPos,
			gameData.c.viewDirection, std::min(dist, weaponStats.range) , entityHitDistance,
			weaponStats.getAccuracyAdjusted());

		//std::cout << targetedEntity << "\n";

		if (targetedEntity)
		{
			raycastBlock = nullptr;
			blockToPlace = {};
		}

		if (raycastBlock && !grassBench::sheetRunning()) // the sheet's tiles: no outline
		{
			//todo special function here
			if (raycastBlock->getType() != BlockTypes::water)
			{
				auto collider = raycastBlock->getCollider();
				collider.offset.y -= (1.f - collider.size.y) / 2.f;
				programData.gyzmosRenderer.drawCube(rayCastPos, collider.offset, collider.size);

				if (raycastBlock->hasSecondCollider())
				{
					auto collider = raycastBlock->getSecondCollider();
					collider.offset.y -= (1.f - collider.size.y) / 2.f;
					programData.gyzmosRenderer.drawCube(rayCastPos, collider.offset, collider.size);
				}

			}
			else
			{
				gameData.currentBlockBreaking = {};
			}
		}
		else
		{
			gameData.currentBlockBreaking = {};
		}

		//place blocks
		//if (!gameData.escapePressed)
		{


			if (item.isBlock())
			{
				if (platform::isKeyReleased(platform::Button::Z)) { item.type--; }
				if (platform::isKeyReleased(platform::Button::X)) { item.type++; }

				item.type = glm::clamp(item.type, (unsigned short)1u,
					(unsigned short)(BlocksCount - 1u));
			}


			if (platform::isKeyHeld(platform::Button::LeftCtrl)
				&& (platform::isLMousePressed() || platform::isRMousePressed())
				)
			{
				if (player.otherPlayerSettings.gameMode == OtherPlayerSettings::CREATIVE
					&&
					blockToPlace)
				{
					auto b = gameData.chunkSystem.getBlockSafe(rayCastPos);
					if (b)
					{
						Item newItem(b->getType());

						item = newItem;

						forceOverWriteItem(player.inventory, 0, gameData.currentItemSelected, item);

					}
				}

			}
			else
				if (platform::isKeyHeld(platform::Button::LeftAlt))
				{
					if (platform::isRMouseReleased())
					{
						if (blockToPlace)
						{
							gameData.point = *blockToPlace;
						}
					}
					else if (platform::isLMouseReleased())
					{
						if (blockToPlace)
						{
							gameData.pointSize = *blockToPlace - gameData.point;
						}
					}
				}
				else if (!platform::isKeyHeld(platform::Button::LeftCtrl))
				{

					static float soundTimer = 0;
					if (platform::isLMousePressed())
					{
						soundTimer = 0;
					}

					if (platform::isRMousePressed())
					{
						bool didAction = 0;
						Chunk *c = 0;
						std::vector<unsigned char> blockData;
						auto b = gameData.chunkSystem.getBlockAndData(rayCastPos, blockData, c);
						if(b)
						{
							
							auto actionType = isInteractable(b->getType());


							if (player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr)->isPaint())
							{
								auto &item = *player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr);

								int paintType = item.type - soap;

								paintBlock(paintType, *b, *c, rayCastPos, blockData);

								


							}else
							if (actionType)
							{
								didAction = true;


								gameData.interaction = {};
								gameData.currentBlockInteractionRevisionNumber++;
								gameData.interaction.blockInteractionType = actionType;
								gameData.interaction.block = b->getType();
								gameData.interaction.blockInteractionPosition = rayCastPos;

								if (actionType == InteractionTypes::structureBaseBlock)
								{
									auto baseBlock = c->blockData.getBaseBlock(
										modBlockToChunk(rayCastPos.x), rayCastPos.y, modBlockToChunk(rayCastPos.z));
									if (baseBlock)
									{
										gameData.interaction.baseBlockHolder = *baseBlock;
									}
								}

								sendBlockInteractionMessage(player.entityId, rayCastPos,
									b->getType(), gameData.currentBlockInteractionRevisionNumber);
								
								gameData.insideInventoryMenu = false;
								gameData.currentInventoryTab = 0;

								if (actionType >= InteractionTypes::craftingTable &&
									actionType < InteractionTypes::structureBaseBlock
									)
								{
									gameData.insideInventoryMenu = true;
									gameData.currentInventoryTab = INVENTORY_TAB_CRAFTING;
								}

								if (actionType == InteractionTypes::chestInteraction)
								{
									gameData.insideInventoryMenu = true;
									gameData.currentInventoryTab = INVENTORY_TAB_CHEST;
								}

								//reset crafting table
								// TODO!!! exit menu thingy here
								//gameData.craftingTableInventory = {};
							}

						}

						// What a placed block goes on: the targeted block, or, when
						// that is a plant (tall grass, a flower), the block under it,
						// and the block goes into the plant's cell (track 3c).
						glm::ivec3 placeAgainstPos = rayCastPos;
						Block *placeAgainstBlock = raycastBlock;
						if (!didAction && item.isBlock() && raycastBlock && raycastBlock->isCrossMesh())
						{
							blockToPlace = rayCastPos;
							placeAgainstPos = rayCastPos - glm::ivec3(0, 1, 0);
							placeAgainstBlock = gameData.chunkSystem.getBlockSafe(placeAgainstPos.x,
								placeAgainstPos.y, placeAgainstPos.z);
						}

						if (!didAction)
						{

							//TODO
							//also send the time so the server can know from when to simulate that.
							if (item.isEatable())
							{

								bool allowed = true;
								{
									auto effects = getItemEffects(item, player.inventory);
									int healing = getItemHealing(item, player.inventory);

									//can't eat if satiety doesn't allow it
									if (effects.allEffects[Effects::Saturated].timerMs > 0 &&
										player.effects.allEffects[Effects::Saturated].timerMs > 0
										)
									{
										allowed = 0;
									}
									else
									{
										player.life.life += healing;
										player.effects.applyEffects(effects);
										player.life.sanitize();
									}
								}

								if (allowed)
								{
									Packet_ClientUsedItem data;
									data.from = gameData.currentItemSelected;
									data.itemType = item.type;
									data.revisionNumber = player.inventory.revisionNumber;

									sendPacket(getServer(), headerClientUsedItem, player.entityId,
										&data, sizeof(data), true, channelChunksAndBlocks);

									if (item.isConsumedAfterUse() && player.otherPlayerSettings.gameMode ==
										OtherPlayerSettings::SURVIVAL)
									{
										item.counter--;
										if (item.counter <= 0)
										{
											item = {};
										}
									}
								};

							}else
							if (item.isItemThatCanBeUsed())
							{

								Packet_ClientUsedItem data;
								data.from = gameData.currentItemSelected;
								data.itemType = item.type;
								data.revisionNumber = player.inventory.revisionNumber;
								bool good = true;

								if (item.isPaint())
								{
									data.position = rayCastPos;
								}
								else if(blockToPlace)
								{
									data.position = *blockToPlace;
								}
								else
								{
									good = false;
								}

								data.eventId = gameData.undoQueue.currentEventId;

								if (good)
								{
									sendPacket(getServer(), headerClientUsedItem, player.entityId,
										&data, sizeof(data), true, channelChunksAndBlocks);

									if (item.isConsumedAfterUse() && player.otherPlayerSettings.gameMode ==
										OtherPlayerSettings::SURVIVAL)
									{
										item.counter--;
										if (item.counter <= 0)
										{
											item = {};
										}
									}
								}
								

							}
							else if (blockToPlace && item.isBlock())
							{
								bool dontPlace = false;

								//todo intersect other entities
								if (isColidable(item.type))
								{
									if (boxColideBlock(
										player.entity.position,
										player.entity.getColliderSize(),
										*blockToPlace
										))
									{
										dontPlace = true;
									}
								};

								int faceDirection = facingDirection;
								int isOnWall = 0;

								if (!dontPlace &&
									(isWallMountedBlock(item.type) ||
									isWallMountedOrStangingBlock(item.type))
									)
								{

									if (!blockToPlace)
									{
										dontPlace = true;
									}
									else
									{
										bool skipNextStep = 0;
										if (isWallMountedOrStangingBlock(item.type))
										{
											glm::ivec3 placeDiff = *blockToPlace - placeAgainstPos;

											if (placeDiff == glm::ivec3(0, 1, 0))
											{
												//good
												skipNextStep = true;
											}
											else if (placeDiff == glm::ivec3(0, -1, 0))
											{
												//bad 
												dontPlace = true;
												skipNextStep = true;
											}


										}

										if (!skipNextStep)
										{
											glm::ivec3 placeDiff = *blockToPlace - placeAgainstPos;

											if (placeDiff == glm::ivec3(1, 0, 0) ||
												placeDiff == glm::ivec3(-1, 0, 0) ||
												placeDiff == glm::ivec3(0, 0, 1) ||
												placeDiff == glm::ivec3(0, 0, -1))
											{
												//todo walls as well
												if (placeAgainstBlock &&
													placeAgainstBlock->canWallMountedBlocksBePlacedOn())
												{
													isOnWall = true;
													//good
													//we place ladders only on blocks

													if (placeDiff == glm::ivec3(1, 0, 0))
													{
														faceDirection = 1;
													}
													else if (placeDiff == glm::ivec3(-1, 0, 0))
													{
														faceDirection = 3;
													}
													else if (placeDiff == glm::ivec3(0, 0, 1))
													{
														faceDirection = 0;
													}
													else if (placeDiff == glm::ivec3(0, 0, -1))
													{
														faceDirection = 2;
													}

												}
												else
												{
													dontPlace = true;
												}
											}
											else
											{
												dontPlace = true;
											}

											
										}

									}

									
								}

								if (!dontPlace)
								{
									// The plant in the cell and the blades on grass below
									// it go as the block is placed (track 3a, 3c); the
									// server turns the grass to dirt.
									BlockType replacedType = 0;
									BlockType belowType = 0;
									{
										Block *replaced = gameData.chunkSystem.getBlockSafe(blockToPlace->x,
											blockToPlace->y, blockToPlace->z);
										Block *below = gameData.chunkSystem.getBlockSafe(blockToPlace->x,
											blockToPlace->y - 1, blockToPlace->z);
										if (replaced) { replacedType = replaced->getType(); }
										if (below) { belowType = below->getType(); }
									}

									//place block
									bool placed = gameData.chunkSystem.placeBlockByClient(*blockToPlace,
										gameData.currentItemSelected,
										gameData.undoQueue,
										gameData.entityManager.localPlayer.entity.position,
										gameData.lightSystem,
										player.inventory,
										player.otherPlayerSettings.gameMode == OtherPlayerSettings::SURVIVAL,
										faceDirection, topPartForSlabs, isOnWall, gameData.entityManager
									);

									if (placed)
									{
										const glm::dvec3 cell = glm::dvec3(*blockToPlace);
										if (isCrossMesh(replacedType))
										{
											impact::play(impact::getBlockMaterial(replacedType), impact::sourceHand,
												impact::eventBreak, cell, glm::vec3(0, 1, 0), replacedType);
										}
										if (belowType == BlockTypes::grassBlock || belowType == BlockTypes::yellowGrass)
										{
											impact::play(impact::materialPlant, impact::sourceHand, impact::eventBreak,
												cell - glm::dvec3(0, 0.35, 0), glm::vec3(0, 1, 0), BlockTypes::grass);
										}
									}


									std::vector<unsigned char> blockData;
									auto b = gameData.chunkSystem.getBlockAndData(*blockToPlace,
										blockData, c);


									auto itemLast = player.inventory.getItemFromIndex(8, nullptr);
									if (itemLast && itemLast->isPaint())
									{


										int paintType = itemLast->type - soap;
										paintBlock(paintType, *b, *c, *blockToPlace, blockData);

										Packet_ClientUsedItem data;
										data.from = 8;
										data.itemType = itemLast->type;
										data.revisionNumber = player.inventory.revisionNumber;

										data.position = *blockToPlace;
										data.eventId = gameData.undoQueue.currentEventId;

										sendPacket(getServer(), headerClientUsedItem, player.entityId,
											&data, sizeof(data), true, channelChunksAndBlocks);
									}

									AudioEngine::playSound(getSoundForBlockStepping(item.type),
										PLACED_BLOCK_SOUND_VOLUME);

									computeNeighbourChangeUpdate(blockToPlace->x, blockToPlace->y, blockToPlace->z);


								}
								
							}
						};

							
					}
					else if (platform::isLMouseHeld() && raycastBlock
						&& !item.isWeapon()
						)
					{
						if (gameData.currentBlockBreaking.breaking &&
							gameData.currentBlockBreaking.tool != gameData.currentItemSelected)
						{
							gameData.currentBlockBreaking.breaking = false;
						}

						if (!gameData.currentBlockBreaking.breaking)
						{
							gameData.currentBlockBreaking.breaking = true;
							gameData.currentBlockBreaking.pos = rayCastPos;
							gameData.currentBlockBreaking.tool = gameData.currentItemSelected;

							if (player.otherPlayerSettings.gameMode == OtherPlayerSettings::SURVIVAL)
							{
								gameData.currentBlockBreaking.timer = computeMineDurationTime(raycastBlock->getType(),
									*player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr));
								gameData.currentBlockBreaking.totalTime = gameData.currentBlockBreaking.timer;
							}
							else
							{
								gameData.currentBlockBreaking.totalTime = 0.3;
								gameData.currentBlockBreaking.timer = 0.3;

								if (platform::isLMousePressed())
								{
									gameData.currentBlockBreaking.totalTime = 0;
									gameData.currentBlockBreaking.timer = 0;
								}
							}
						}



						if (rayCastPos != gameData.currentBlockBreaking.pos)
						{
							gameData.currentBlockBreaking = {};
							soundTimer = 0;
						}
						else
						{
							gameData.currentBlockBreaking.timer -= deltaTime;
							
							// Milestone G4: where the ray meets the block, just in
							// front of it, for the strike's debris.
							const glm::dvec3 strikePoint = cameraRayPos
								+ glm::dvec3(gameData.c.viewDirection) * double(std::max(raycastDist - 0.03f, 0.f));

							if (gameData.currentBlockBreaking.timer <= 0)
							{
								// The impact table's break: the block's sound, by
								// what broke it, and its pieces.
								const auto brokenType = raycastBlock->getType();
								impact::play(impact::getBlockMaterial(brokenType), impact::getSource(item),
									impact::eventBreak, strikePoint, -gameData.c.viewDirection, brokenType);

								//break block
								gameData.chunkSystem.breakBlockByClient(rayCastPos
									, gameData.undoQueue,
									gameData.entityManager.localPlayer.entity.position,
									gameData.lightSystem, gameData.entityManager);
								gameData.currentBlockBreaking = {};

								auto b = gameData.chunkSystem.getBlockSafe(rayCastPos.x, rayCastPos.y, rayCastPos.z);
								computeNeighbourChangeUpdate(rayCastPos.x, rayCastPos.y, rayCastPos.z);


							}
							else
							{
								if (soundTimer <= 0)
								{
									soundTimer = 0.2;
									const auto struckType = raycastBlock->getType();
									impact::play(impact::getBlockMaterial(struckType), impact::getSource(item),
										impact::eventHit, strikePoint, -gameData.c.viewDirection, struckType);
								}
								soundTimer -= deltaTime;
							}

						}
					}
					else
					{
						soundTimer = 0;
						gameData.currentBlockBreaking = {};
					}
				}

			

		};

	}
	else
	{
		gameData.currentBlockBreaking = {};
	}
	
#pragma endregion

#pragma region get player positions and stuff

	glm::ivec3 blockPositionPlayer = from3DPointToBlock(gameData.c.position);
	bool underWater = 0;
	auto inBlock = gameData.chunkSystem.getBlockSafe(blockPositionPlayer);
	if (inBlock)
	{
		if (inBlock->getType() == BlockTypes::water)
		{
			underWater = 1;
		}
	}

	glm::vec3 posFloat = {};
	glm::ivec3 posInt = {};
	gameData.c.decomposePosition(posFloat, posInt);

#pragma endregion


	// Escape hides the map late in the frame, after the map has queued its
	// chunk textures for the 2D renderer; releasing them then makes the
	// frame's flush bind freed textures (a wgpu abort). So the textures are
	// released here, at the start of the next frame.
	if (!gameData.isInsideMapView && !gameData.mapEngine.mapChunks.empty())
	{
		gameData.mapEngine.close();
	}

	if (!stopMainInput || gameData.isInsideMapView)
	{
		if (platform::isKeyReleased(platform::Button::M))
		{
			if (gameData.isInsideMapView)
			{
				gameData.isInsideMapView = false;
				gameData.mapEngine.close();
			}
			else
			{
				gameData.isInsideMapView = true;
				gameData.mapEngine.open(programData,
					{posInt.x, posInt.z}, gameData.chunkSystem);
			}
		}
	}



#pragma region update lights

	gameData.gameplayFrameProfiler.startSubProfile("lightsSystem"); frameTrace::begin(frameTrace::lights);
	gameData.lightSystem.update(gameData.chunkSystem);
	frameTrace::end(frameTrace::lights); gameData.gameplayFrameProfiler.endSubProfile("lightsSystem");

#pragma endregion



	//
#pragma region weather and time

	// Milestone G1: the server's clock and weather, advanced here between
	// its packets. The client control panel can override either, to look at
	// a time or a weather without changing the world.
	static bool overrideDayTime = false;
	static float overriddenDayTime = 0.25f;
	static bool overrideWeather = false;
	static int overriddenWeather = weatherClear;
	static int overriddenNextWeather = weatherRain;
	static float overriddenTransition = 0;

	auto &worldClock = getClientWorldClock();
	worldClock.advance(deltaTime);

	float dayTime = overrideDayTime ? overriddenDayTime : worldClock.dayTime();
	// OURCRAFT_DAY_TIME=0..1 holds the time of day, for scripted screenshots.
	// With a + after it (0.29+) it starts there and runs on at the world
	// clock's speed, for watching what the moving sun does from a fixed spot.
	{
		static const char *environmentDayTimeText = std::getenv("OURCRAFT_DAY_TIME");
		static const float environmentDayTime = environmentDayTimeText ? (float)std::atof(environmentDayTimeText) : -1.f;
		static const bool environmentDayTimeRuns = environmentDayTimeText
			&& std::string(environmentDayTimeText).find('+') != std::string::npos;
		static double environmentDaySeconds = 0;
		if (environmentDayTime >= 0)
		{
			dayTime = environmentDayTime;
			if (environmentDayTimeRuns)
			{
				environmentDaySeconds += deltaTime;
				dayTime = std::fmod(environmentDayTime
					+ (float)(environmentDaySeconds / std::max(worldClock.dayLengthSeconds, 1.f)), 1.f);
			}
		}
	}
	// The grass bench (roadmap G0): its presets, bookmarks and contact
	// sheet, and the day time it holds. The sheet's tiles are the world
	// alone: no HUD (nor debug windows, below).
	grassBench::update(programData.renderer);
	grassBench::handleKeys();
	if (float held = 0; grassBench::heldDayTime(held)) { dayTime = held; }
	if (grassBench::sheetRunning()) { gameData.showUI = false; }
	programData.renderer.sunPos = calculateSunPosition(dayTime);

	programData.renderer.weather = worldClock.look();
	if (overrideWeather)
	{
		programData.renderer.weather = mixWeatherLooks(getWeatherLook(overriddenWeather),
			getWeatherLook(overriddenNextWeather), overriddenTransition);
	}
	if (int held = 0; grassBench::heldWeather(held)) { programData.renderer.weather = getWeatherLook(held); }
	// OURCRAFT_WEATHER=<name> (clear, rain, snow, ...: the weathers' names)
	// holds that weather's look, for scripted screenshots.
	{
		static const int environmentWeather = []()
		{
			const char *env = std::getenv("OURCRAFT_WEATHER");
			if (!env) { return -1; }
			for (int i = 0; i < WEATHER_COUNT; i++)
			{
				if (std::string(getWeatherName(i)) == env) { return i; }
			}
			std::cout << "OURCRAFT_WEATHER: no weather named " << env << "\n";
			return -1;
		}();
		if (environmentWeather >= 0) { programData.renderer.weather = getWeatherLook(environmentWeather); }
	}
	// OURCRAFT_WEATHER_CHANGE=<from>><to>:<start>:<length> (seconds into the
	// run) turns one weather's look into another's, as the world clock's
	// transitions do, for scripted runs: rain>clear:15:10.
	{
		struct Change { int from = -1, to = -1; float start = 0, length = 1; };
		static const Change change = []()
		{
			Change c;
			const char *env = std::getenv("OURCRAFT_WEATHER_CHANGE");
			if (!env) { return c; }
			char from[16] = {}, to[16] = {};
			if (std::sscanf(env, "%15[a-z]>%15[a-z]:%f:%f", from, to, &c.start, &c.length) != 4) { return c; }
			for (int i = 0; i < WEATHER_COUNT; i++)
			{
				if (std::string(getWeatherName(i)) == from) { c.from = i; }
				if (std::string(getWeatherName(i)) == to) { c.to = i; }
			}
			return c;
		}();
		static double seconds = 0;
		seconds += deltaTime;
		if (change.from >= 0 && change.to >= 0)
		{
			float t = std::clamp((float)(seconds - change.start) / std::max(change.length, 0.01f), 0.f, 1.f);
			programData.renderer.weather = mixWeatherLooks(getWeatherLook(change.from), getWeatherLook(change.to),
				t * t * (3 - 2 * t));
		}
	}

	// While the weather's fog is whole (rain, a storm, snow), only the
	// chunks it leaves to be seen are loaded: its end and a chunk more, plus
	// the circle's edge, whose chunks never draw (they only let their
	// neighbours bake), so less is baked, streamed, drawn and shadowed. As
	// soon as the fog starts to thin it is all of the view distance again;
	// the horizon fog hides the ring while it comes back.
	{
		const WeatherLook &look = programData.renderer.weather;
		int square = 0;
		if (look.fog >= 0.99f)
		{
			const float reach = look.fogEnd + CHUNK_SIZE;
			square = std::max(2 * (int)std::ceil(reach / CHUNK_SIZE + 1.6f), 6);
		}
		gameData.chunkSystem.setLoadSquare(square);
	}

	// Milestone G1b: the rain's sound, from what falls on the player's column:
	// none in the desert or under snow, muffled under a roof, faint under water.
	{
		float rainSound = 0;
		const int preview = programData.renderer.precipitationPreview;
		if (Chunk *chunk = gameData.chunkSystem.getChunkSafeFromBlockPos(blockPositionPlayer.x, blockPositionPlayer.z))
		{
			const int lx = modBlockToChunk(blockPositionPlayer.x);
			const int lz = modBlockToChunk(blockPositionPlayer.z);
			int top = 0;
			for (int y = CHUNK_HEIGHT - 1; y >= 0; y--)
			{
				if (blockStopsRain(chunk->data.unsafeGet(lx, y, lz).getType())) { top = y + 1; break; }
			}
			const int kind = preview ? preview : precipitationForColumn(chunk->data.biome, top,
				programData.renderer.weather.rain, programData.renderer.weather.snow);
			if (kind == precipitationRain)
			{
				const bool covered = top > blockPositionPlayer.y + 1;
				rainSound = programData.renderer.weather.rain * (covered ? 0.35f : 1.f) * (underWater ? 0.15f : 1.f);
				// Milestone G3: drops on the screen in the open, more looking up.
				if (!covered && !underWater)
				{
					const float up = glm::clamp(gameData.c.viewDirection.y * 0.5f + 0.5f, 0.f, 1.f);
					postModifiers::hold(postModifiers::rainOnLens,
						programData.renderer.weather.rain * glm::mix(0.35f, 1.f, up));
				}
			}
		}
		AudioEngine::setRainSound(rainSound * 0.8f);
	}

	// Milestone G1b: lightning. The server's strikes flash the sky (by the
	// weather's look: more ambient and sky light, the grey sky bright) and
	// their thunder comes after the sound's delay, a block a meter.
	{
		static float flashTime = -1; // since the last flash began; below 0, none
		static float flashStrength = 0;
		struct PendingThunder { float delay, level; bool close; };
		static std::vector<PendingThunder> pendingThunder;

		for (glm::ivec2 strike : getClientLightningStrikes())
		{
			const float distance = glm::length(glm::vec2(strike) - glm::vec2(gameData.c.position.x, gameData.c.position.z));
			if (distance > 800) { continue; }
			const float strength = glm::clamp(1.2f - distance / 450.f, 0.25f, 1.f);
			flashStrength = flashTime >= 0 ? std::max(flashStrength, strength) : strength;
			flashTime = 0;
			if (pendingThunder.size() < 8)
			{
				pendingThunder.push_back({distance / 343.f, glm::clamp(1.15f - distance / 520.f, 0.15f, 1.f), distance < 90});
			}
		}
		getClientLightningStrikes().clear();

		for (auto it = pendingThunder.begin(); it != pendingThunder.end();)
		{
			it->delay -= deltaTime;
			if (it->delay <= 0) { AudioEngine::playThunder(it->level, it->close); it = pendingThunder.erase(it); }
			else { ++it; }
		}

		if (flashTime >= 0)
		{
			flashTime += deltaTime;
			// Two quick flickers, then a fade.
			const float t = flashTime;
			float flash = t < 0.06f ? 1.f : t < 0.12f ? 0.25f : t < 0.2f ? 0.85f : 0.85f * std::exp(-(t - 0.2f) / 0.25f);
			flash *= flashStrength;
			if (t > 1.5f) { flashTime = -1; flash = 0; }

			auto &look = programData.renderer.weather;
			look.ambientStrength += flash * 1.5f;
			look.skyLightDrop -= flash * 6.f;
			look.skyDarken += (-1.5f - look.skyDarken) * flash;
		}
	}

#pragma endregion


#pragma region chunks and rendering

	{
		gameData.gameplayFrameProfiler.startSubProfile("chunkSystem"); frameTrace::begin(frameTrace::chunkSystem);
		gameData.chunkSystem.update(blockPositionPlayer, deltaTime, gameData.undoQueue,
			gameData.lightSystem, gameData.interaction, threadPoolForChunkBaking, programData.renderer, gameData.entityManager);
		frameTrace::end(frameTrace::chunkSystem); gameData.gameplayFrameProfiler.endSubProfile("chunkSystem");
	}


#pragma region screen effects
	// Milestone G2: the screen effects held from the player's state, and the
	// splash going under water (lastFrameInWater is last frame's, until the
	// water drops below set it).
	{
		const bool survival = player.otherPlayerSettings.gameMode == OtherPlayerSettings::SURVIVAL;
		const float lifeLeft = player.life.maxLife > 0 ? player.life.life / (float)player.life.maxLife : 1.f;
		if (survival && !gameData.killed && lifeLeft < 0.35f)
		{
			// From nothing at a third of the life to full at a tenth.
			postModifiers::hold(postModifiers::lowHealth, glm::clamp((0.35f - lifeLeft) / 0.25f, 0.f, 1.f));
		}
		if (player.effects.allEffects[Effects::Poisoned].timerMs > 0)
		{
			postModifiers::hold(postModifiers::poisoned);
		}
		postModifiers::hold(postModifiers::overcast, programData.renderer.weather.overcast);
		// Swimming at the surface takes the camera in and out every few
		// frames: only a dive after a second out of the water splashes.
		static float secondsOutOfWater = 0;
		if (underWater && !gameData.lastFrameInWater && secondsOutOfWater > 1.f)
		{
			postModifiers::trigger(postModifiers::splash);
		}
		secondsOutOfWater = underWater ? 0.f : secondsOutOfWater + deltaTime;
	}
#pragma endregion

	// Milestone G3: water drops on the screen coming out of the water (they
	// were lens dirt in the bloom pass), gone at once going back under.
	if (gameData.lastFrameInWater && !underWater)
	{
		postModifiers::trigger(postModifiers::surfacing);
	}
	if (underWater)
	{
		postModifiers::stop(postModifiers::surfacing);
	}
	gameData.lastFrameInWater = underWater;


	if(w != 0 && h != 0 && !gameData.isInsideMapView)
	{

		gameData.gameplayFrameProfiler.startSubProfile("rendering"); frameTrace::begin(frameTrace::rendering);

		//programData.renderer.render(data, gameData.c, programData.texture);
		programData.renderer.renderFromBakedData(gameData.chunkSystem, 
			gameData.c, programData, programData.blocksLoader, gameData.entityManager,
			programData.modelsManager, 
			gameData.adaptiveExposure, gameData.showLightLevels,
			gameData.point, underWater, w, h, deltaTime, dayTime, gameData.currentSkinTextureId,
			gameData.handHit, isPlayerMovingSpeed, gameData.playerFOVHandTransform,
			gameData.currentItemSelected,
			gameData.showUI, gameData.playersConnectionData
			);


		if (gameData.currentBlockBreaking.breaking)
		{
			programData.renderer.renderDecal(rayCastPos, gameData.c, *raycastBlock,
				programData, 1-(gameData.currentBlockBreaking.timer / gameData.currentBlockBreaking.totalTime));
		}


		gameData.c.lastFrameViewProjMatrix =
			gameData.c.getProjectionMatrix() * gameData.c.getViewMatrix();

		frameTrace::end(frameTrace::rendering); gameData.gameplayFrameProfiler.endSubProfile("rendering");
	}
#pragma endregion


#pragma region drop entities that are too far

	gameData.entityManager.dropEntitiesThatAreTooFar({blockPositionPlayer.x,blockPositionPlayer.z},
		gameData.chunkSystem.effectiveSquare());


#pragma endregion


//steppings sound
#pragma region steppings sounds

	{
		static float timer = 0;

		const float shortestTimer = 0.3;
		const float longestTimer = 0.7;

		//player.entity.forces.colidesBottom() && 
		if (isPlayerMovingSpeed)
		{
			auto blockPos = from3DPointToBlock(player.entity.position - glm::dvec3(0, 0.1, 0));
			auto block = gameData.chunkSystem.getBlockSafe(blockPos.x, blockPos.y, blockPos.z);

			if (block)
			{
				auto sound = getSoundForBlockStepping(block->getType());

				if (sound)
				{
					if (timer <= 0)
					{
						timer = glm::mix(longestTimer, shortestTimer, isPlayerMovingSpeed);
						AudioEngine::playSound(sound, STEPPING_SOUND_VOLUME);
					}
					timer -= deltaTime;
				}
				else
				{
					timer = 0;
				}
			}
			else
			{
				timer = 0;
			}
		}
		else
		{
			timer = 0;
		}
	}

#pragma endregion

	
#pragma region debug and gyzmos stuff
	
	if (!gameData.isInsideMapView)
	{




		if (gameData.renderBox)
		{
			//programData.gyzmosRenderer.drawCube(from3DPointToBlock(point));
			programData.gyzmosRenderer.drawCube(gameData.point);

			if (gameData.pointSize != glm::ivec3{})
			{
				programData.gyzmosRenderer.drawCube(from3DPointToBlock(gameData.point + glm::ivec3(gameData.pointSize)));
				programData.gyzmosRenderer.drawCube(from3DPointToBlock(gameData.point + glm::ivec3(gameData.pointSize) - glm::ivec3(1, 0, 0)));
				programData.gyzmosRenderer.drawCube(from3DPointToBlock(gameData.point + glm::ivec3(gameData.pointSize) - glm::ivec3(0, 1, 0)));
				programData.gyzmosRenderer.drawCube(from3DPointToBlock(gameData.point + glm::ivec3(gameData.pointSize) - glm::ivec3(0, 0, 1)));
			}
		}


		auto drawPlayerBox = [&](glm::dvec3 pos, glm::vec3 boxSize)
		{
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x / 2, 0, boxSize.z / 2),
				pos + glm::dvec3(boxSize.x / 2, 0, -boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x / 2, 0, -boxSize.z / 2),
				pos + glm::dvec3(-boxSize.x / 2, 0, -boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(-boxSize.x / 2, 0, -boxSize.z / 2),
				pos + glm::dvec3(-boxSize.x / 2, 0, boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(-boxSize.x / 2, 0, boxSize.z / 2),
				pos + glm::dvec3(boxSize.x / 2, 0, boxSize.z / 2));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x / 2, boxSize.y, boxSize.z / 2),
				pos + glm::dvec3(boxSize.x / 2, boxSize.y, -boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x / 2, boxSize.y, -boxSize.z / 2),
				pos + glm::dvec3(-boxSize.x / 2, boxSize.y, -boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(-boxSize.x / 2, boxSize.y, -boxSize.z / 2),
				pos + glm::dvec3(-boxSize.x / 2, boxSize.y, boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(-boxSize.x / 2, boxSize.y, boxSize.z / 2),
				pos + glm::dvec3(boxSize.x / 2, boxSize.y, boxSize.z / 2));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x / 2, 0, boxSize.z / 2),
				pos + glm::dvec3(boxSize.x / 2, boxSize.y, boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x / 2, 0, -boxSize.z / 2),
				pos + glm::dvec3(boxSize.x / 2, boxSize.y, -boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(-boxSize.x / 2, 0, -boxSize.z / 2),
				pos + glm::dvec3(-boxSize.x / 2, boxSize.y, -boxSize.z / 2));
			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(-boxSize.x / 2, 0, boxSize.z / 2),
				pos + glm::dvec3(-boxSize.x / 2, boxSize.y, boxSize.z / 2));
		};

		auto drawBox = [&](glm::dvec3 pos, glm::vec3 boxSize)
		{
			programData.gyzmosRenderer.drawLine(pos,
				pos + glm::dvec3(boxSize.x, 0, 0));

			programData.gyzmosRenderer.drawLine(pos,
				pos + glm::dvec3(0, 0, boxSize.z));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x, 0, 0),
				pos + glm::dvec3(boxSize.x, 0, boxSize.z));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(0, 0, boxSize.z),
				pos + glm::dvec3(boxSize.x, 0, boxSize.z));



			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(0,boxSize.y,0),
				pos + glm::dvec3(boxSize.x, boxSize.y, 0));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(0, boxSize.y, 0),
				pos + glm::dvec3(0, boxSize.y, boxSize.z));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x, boxSize.y, 0),
				pos + glm::dvec3(boxSize.x, boxSize.y, boxSize.z));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(0, boxSize.y, boxSize.z),
				pos + glm::dvec3(boxSize.x, boxSize.y, boxSize.z));


			programData.gyzmosRenderer.drawLine(pos,
				pos + glm::dvec3(0, boxSize.y, 0));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x, 0, 0),
				pos + glm::dvec3(boxSize.x, boxSize.y, 0));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(0, 0, boxSize.z),
				pos + glm::dvec3(0, boxSize.y, boxSize.z));

			programData.gyzmosRenderer.drawLine(pos + glm::dvec3(boxSize.x, 0, boxSize.z),
				pos + glm::dvec3(boxSize.x, boxSize.y, boxSize.z));
		};

		if (player.otherPlayerSettings.gameMode == OtherPlayerSettings::CREATIVE)
		{
			//todo sort the chunks in the chunk system once and than keep that vector because we need it
			int maxCount = 100;
			for (auto &c : gameData.chunkSystem.loadedChunks)
			{
				if (c)
				{

					for (auto &b : c->blockData.baseBlocks)
					{

						glm::ivec3 pos = fromHashValueToBlockPosinChunk(b.first);
						glm::vec3 size = {b.second.sizeX,b.second.sizeY,b.second.sizeZ};

						if (size.x != 0 && size.y != 0 && size.z != 0)
						{
							maxCount--;

							glm::dvec3 posD = pos + glm::ivec3(c->data.x * CHUNK_SIZE,0, c->data.z * CHUNK_SIZE);
							posD += glm::dvec3(0.5, -0.5, 0.5);
							posD += glm::ivec3(b.second.offsetX, b.second.offsetY, b.second.offsetZ);

							drawBox(posD, size);
						}

						if (maxCount <= 0)
						{
							break;
						}
					}


				}

				if (maxCount <= 0)
				{
					break;
				}
			}
		};


		if (gameData.renderColliders)
		{

			gameData.entityManager.renderColiders(programData.gyzmosRenderer, 
				gameData.c);

		}


		//programData.gyzmosRenderer.drawLine(
		//	gameData.point,
		//	glm::vec3(gameData.point) + glm::vec3(gameData.pointSize));

		if (gameData.renderPlayerPos)
		{
			programData.gyzmosRenderer.drawCube(blockPositionPlayer);
		}

		programData.gyzmosRenderer.render(gameData.c, posInt, posFloat);

	}

#pragma endregion


	auto centerChunk = gameData.chunkSystem.getChunkSafeFromBlockPos(posInt.x, posInt.z);

#pragma region imgui
	
	bool terminate = false;

#if REMOVE_IMGUI == 0

	grassBench::panel(programData.renderer);
	colorCorrection::panel();
	if (getShadingSettings().debugMenus && !grassBench::sheetRunning())
	{
		gameData.gameplayFrameProfiler.startSubProfile("imgui"); frameTrace::begin(frameTrace::imgui);

		//if (ImGui::Begin("camera controll", &gameData.escapePressed))
		ImGui::PushStyleColor(ImGuiCol_WindowBg, {26/255.f,26/255.f,26/255.f,0.5f});
		// Its place, so the other debug windows keep off its title bar (and
		// its collapse arrow): keepDebugWindowOffClientControl.
		const bool clientControlOpen = ImGui::Begin("client controll", nullptr, debugWindowFlags);
		clientControlWindowPos = ImGui::GetWindowPos();
		clientControlWindowSize = ImGui::GetWindowSize();
		if (clientControlOpen)
		{
			crt::debugUi();
			postModifiers::debugUi();
			impact::debugUi(gameData.c.position, gameData.c.viewDirection);

			// Milestone G1: the world clock and the weather. The world's own
			// controls send the same commands as typing them in chat (/time,
			// /weather), so the server stays the owner and every player sees
			// the change; the preview only changes this screen.
			if (ImGui::CollapsingHeader("Time and weather",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_DefaultOpen))
			{
				auto &clock = getClientWorldClock();
				auto sendServerCommand = [&](const std::string &command)
				{
					std::string text = "/" + command; // the chat's command prefix
					sendPacket(getServer(), headerSendChat, player.entityId,
						text.data(), text.size() + 1, true, channelHandleConnections);
				};

				ImGui::Text("Day %d, time %.3f%s",
					(int)(clock.worldSeconds / std::max(clock.dayLengthSeconds, 1.f)), clock.dayTime(),
					clock.dayCycle ? "" : ", stopped");
				if (clock.weather == clock.nextWeather)
				{
					ImGui::Text("Weather: %s", getWeatherName(clock.weather));
				}
				else
				{
					ImGui::Text("Weather: %s, turning %s (%.0f%%)", getWeatherName(clock.weather),
						getWeatherName(clock.nextWeather), clock.transition * 100.f);
				}

				// The window is narrow: a slider leaves room for the button
				// beside it, and the named times go two to a row.
				const ImGuiStyle &style = ImGui::GetStyle();
				auto widthBeside = [&](const char *button)
				{
					return ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(button).x
						- style.FramePadding.x * 2 - style.ItemSpacing.x;
				};
				const float halfWidth = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2;

				// The biome under the player (its chunk's, G1b), which picks
				// rain, snow or none. BiomesManager's order (shared/biome.cpp).
				if (centerChunk)
				{
					const char *biomeNames[] = {"desert", "plains", "snow", "waste land", "hay land"};
					const int biome = centerChunk->data.biome;
					const char *precipitation = biome == BiomesManager::desert ? "no rain"
						: biome == BiomesManager::snow ? "snow" : "rain";
					ImGui::Text("Biome: %s (%s)", biome < 5 ? biomeNames[biome] : "?", precipitation);
				}

				ImGui::Separator();
				ImGui::TextDisabled("World (server)");

				// /time set
				static float newDayTime = 0.25f;
				ImGui::SetNextItemWidth(widthBeside("Set"));
				ImGui::SliderFloat("##newDayTime", &newDayTime, 0, 1, "time %.3f");
				ImGui::SameLine();
				if (ImGui::Button("Set##time")) { sendServerCommand("time set " + std::to_string(newDayTime)); }
				const char *namedTimes[] = {"sunrise", "noon", "sunset", "midnight"};
				for (int i = 0; i < 4; i++)
				{
					if (i % 2) { ImGui::SameLine(); }
					if (ImGui::Button(namedTimes[i], {halfWidth, 0})) { sendServerCommand(std::string("time set ") + namedTimes[i]); }
				}

				// /time stop, /time start
				bool dayCycle = clock.dayCycle != 0;
				if (ImGui::Checkbox("Day cycle running", &dayCycle))
				{
					sendServerCommand(dayCycle ? "time start" : "time stop");
				}

				// /time length
				static float newDayMinutes = 20;
				ImGui::SetNextItemWidth(widthBeside("Set"));
				ImGui::SliderFloat("##newDayMinutes", &newDayMinutes, 0.5f, 60, "%.1f min a day");
				ImGui::SameLine();
				if (ImGui::Button("Set##length")) { sendServerCommand("time length " + std::to_string(newDayMinutes)); }
				ImGui::TextDisabled("Now %.1f min a day", clock.dayLengthSeconds / 60.f);

				// /weather
				static int newWeather = weatherRain;
				static float newWeatherSeconds = 10;
				ImGui::SetNextItemWidth(halfWidth);
				ImGui::Combo("##newWeather", &newWeather, "clear\0cloudy\0rain\0storm\0snow\0");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(halfWidth);
				ImGui::SliderFloat("##newWeatherSeconds", &newWeatherSeconds, 0, 120, "over %.0f s");
				if (ImGui::Button("Change weather", {-1, 0}))
				{
					sendServerCommand(std::string("weather ") + getWeatherName(newWeather) + " "
						+ std::to_string((int)newWeatherSeconds));
				}
				static float lightningDistance = 60;
				ImGui::SetNextItemWidth(widthBeside("Strike"));
				ImGui::SliderFloat("##lightningDistance", &lightningDistance, 0, 500, "lightning %.0f away");
				ImGui::SameLine();
				if (ImGui::Button("Strike")) { sendServerCommand("lightning " + std::to_string((int)lightningDistance)); }

				ImGui::Separator();
				ImGui::TextDisabled("Preview (this screen)");
				ImGui::PushItemWidth(halfWidth);

				ImGui::Checkbox("Override day time", &overrideDayTime);
				if (overrideDayTime) { ImGui::SliderFloat("Day time", &overriddenDayTime, 0, 1); }

				ImGui::Checkbox("Override weather", &overrideWeather);
				if (overrideWeather)
				{
					ImGui::Combo("Weather", &overriddenWeather, "clear\0cloudy\0rain\0storm\0snow\0");
					ImGui::Combo("Next weather", &overriddenNextWeather, "clear\0cloudy\0rain\0storm\0snow\0");
					ImGui::SliderFloat("Transition", &overriddenTransition, 0, 1);
				}
				ImGui::Combo("Rain or snow", &programData.renderer.precipitationPreview,
					"by biome\0rain\0snow\0");
				ImGui::Checkbox("Rain and snow as particles", &programData.renderer.precipitationParticles);
				if (programData.renderer.precipitationParticles)
				{
					ImGui::SliderFloat("Particle density", &programData.renderer.precipitationDensity, 0, 1);
				}
				// Roadmap F3: the reach is the Grass reach setting (or the
				// bench's Reach while the bench is on).
				ImGui::Text("Grass reach %.0f (the setting; the bench's while it is on)",
					programData.renderer.grassRadius);
				ImGui::SliderFloat("Grass blade density", &programData.renderer.grassDensity, 0, 1);
				ImGui::SliderFloat("Short grass clumps", &programData.renderer.grassClumps, 0, 1);
				// Roadmap G0: GPU times, presets, bookmarks, contact sheet.
				ImGui::Checkbox("Grass bench window", &grassBench::windowOpen());
				// Roadmap S0: the shell-texturing demo on the grass tops,
				// with the demo's own parameters.
				if (ImGui::TreeNode("Shells"))
				{
					ShellSettings &shells = programData.renderer.shells;
					ImGui::SliderInt("Shell count", &shells.count, 0, 64);
					bool byLayer = shells.view != 0;
					ImGui::Checkbox("Colour by layer", &byLayer);
					shells.view = byLayer ? 1 : 0;
					ImGui::SliderFloat("Shell length", &shells.length, 0, 1);
					ImGui::SliderFloat("Distance attenuation", &shells.distanceAttenuation, 0.01f, 3);
					ImGui::SliderFloat("Density", &shells.density, 1, 64, "%.0f");
					ImGui::SliderFloat("Noise min", &shells.noiseMin, 0, 1);
					ImGui::SliderFloat("Noise max", &shells.noiseMax, 0, 1);
					ImGui::SliderFloat("Thickness", &shells.thickness, 0, 10);
					ImGui::SliderFloat("Curvature", &shells.curvature, 0.01f, 10);
					ImGui::SliderFloat("Displacement strength", &shells.displacementStrength, 0, 1);
					ImGui::ColorEdit3("Shell colour", &shells.color[0]);
					ImGui::SliderFloat("Occlusion attenuation", &shells.occlusionAttenuation, 0, 5);
					ImGui::SliderFloat("Occlusion bias", &shells.occlusionBias, 0, 1);
					ImGui::SliderFloat("Shell reach", &shells.reach, 0, 48);
					ImGui::TreePop();
				}
				ImGui::Checkbox("Wet ground and puddles", &programData.renderer.wetGround);
				if (programData.renderer.wetGround)
				{
					ImGui::SliderFloat("Ground wetness", &programData.renderer.groundWetness, 0, 1);
				}
				ImGui::PopItemWidth();
			}

			if (centerChunk)
			{
				ImGui::Text("Vegetaion: %f", centerChunk->data.vegetation);
				ImGui::Text("CellValue X: %d", centerChunk->data.regionCenterX);
				ImGui::Text("CellValue Z: %d", centerChunk->data.regionCenterZ);
			}
	
			int l = player.life.life;
			ImGui::SliderInt("Player Life", &l, 0, 20);
			player.life.life = l;


			int timerMsSatiety = player.effects.allEffects[Effects::Saturated].timerMs;

			ImGui::Text("Satiety Ms: %d", timerMsSatiety);
			ImGui::Text("Satiety s : %d", timerMsSatiety/1000);

			if (ImGui::CollapsingHeader("Camera stuff",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{
				ImGui::Checkbox("Colidable", &gameData.colidable);

				ImGui::DragScalarN("Player Body pos", ImGuiDataType_Double,
					&gameData.entityManager.localPlayer.entity.position[0], 3, 0.01);
				gameData.entityManager.localPlayer.entity.lastPosition 
					= gameData.entityManager.localPlayer.entity.position;

				ImGui::Text("Entity pos: %lf, %lf, %lf", player.entity.position.x, player.entity.position.y, player.entity.position.z);
				ImGui::Text("Entity velocity magnitude: %f", glm::length(player.entity.forces.velocity));
				ImGui::Text("camera float: %f, %f, %f", posFloat.x, posFloat.y, posFloat.z);
				ImGui::Text("camera int: %d, %d, %d", posInt.x, posInt.y, posInt.z);
				ImGui::Text("camera view: %f, %f, %f", gameData.c.viewDirection.x, gameData.c.viewDirection.y, gameData.c.viewDirection.z);

				ImGui::Text("Chunk: %d, %d", divideChunk(posInt.x), divideChunk(posInt.z));

				//ImGui::DragScalarN("Point pos", ImGuiDataType_Double, &point[0], 3, 1);
				ImGui::DragInt3("Point pos", &gameData.point[0]);
				ImGui::DragInt3("Point size", &gameData.pointSize[0]);
				ImGui::Checkbox("Render Box", &gameData.renderBox);
				ImGui::Checkbox("Render Player Pos", &gameData.renderPlayerPos);
				ImGui::Checkbox("Render Coliders", &gameData.renderColliders);

				ImGui::DragScalarN("Entity pos test", ImGuiDataType_Double,
					&gameData.entityTest[0], 3, 0.1);

				ImGui::DragFloat("camera speed", &moveSpeed);

			}

			ImGui::NewLine();

			gameData.pointSize = glm::clamp(gameData.pointSize, glm::ivec3(0, 0, 0), glm::ivec3(64, 64, 64));

			if (ImGui::CollapsingHeader("Light Stuff",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{	
				ImGui::Checkbox("showLightLevels", &gameData.showLightLevels);
				ImGui::SliderInt("skyLightIntensity", &gameData.skyLightIntensity, 0, 15);
				ImGui::SliderFloat("exposure", &gameData.adaptiveExposure.currentExposure, 0.001, 10);
				ImGui::Combo("Tonemapper", &programData.renderer.
					shadingSettings.tonemapper, "ACES\0AgX\0ZCAM\0");

				// Roadmap L0: one part of the light alone (no fog or
				// reflections, the exposure held), the diffuse model, and
				// one roughness and metallic for everything.
				ImGui::Combo("Light shown", &programData.renderer.lightView,
					"All\0Diffuse (sun and light blocks)\0Specular (sun and light blocks)\0Ambient\0");
				ImGui::Combo("Diffuse model", &programData.renderer.diffuseModel, "The game's\0Lambert\0");
				ImGui::Checkbox("##overrideRoughness", &programData.renderer.overrideRoughness);
				ImGui::SameLine();
				ImGui::SliderFloat("roughness for all", &programData.renderer.roughnessOverride, 0, 1);
				ImGui::Checkbox("##overrideMetallic", &programData.renderer.overrideMetallic);
				ImGui::SameLine();
				ImGui::SliderFloat("metallic for all", &programData.renderer.metallicOverride, 0, 1);

				ImGui::SliderFloat3("Sky pos", &programData.renderer.sunPos[0], -1, 1);

				ImGui::ColorPicker3("water color", 
					&programData.renderer.shadingSettings.waterColor[0]);

				ImGui::ColorPicker3("under water color",
					&programData.renderer.shadingSettings.underWaterColor[0]);

				ImGui::SliderFloat("underwaterDarkenStrength",
					&programData.renderer.shadingSettings.underwaterDarkenStrength,
					0, 1);

				ImGui::SliderFloat("underwaterDarkenDistance",
					&programData.renderer.shadingSettings.underwaterDarkenDistance,
					0, 40);

				ImGui::SliderFloat("fogGradientUnderWater",
					&programData.renderer.shadingSettings.fogGradientUnderWater,
					0, 10);

				ImGui::SliderFloat("normal fog",
					&getShadingSettings().fogGradient,
					0, 100);

				if (glm::length(programData.renderer.sunPos[0]) != 0)
				{
					programData.renderer.sunPos = 
						glm::normalize(programData.renderer.sunPos);
				}
				else
				{
					programData.renderer.sunPos = glm::vec3(0, -1, 0);
				}
			}

			auto b = gameData.chunkSystem.getBlockSafe(gameData.point);
			if (b) ImGui::Text("Box Light Value: %d", b->getSkyLight());

			
			ImGui::Text("fps: %d", programData.currentFps);
			if (ImGui::Button("Exit game"))
			{
				terminate = true;
			}

			ImGui::NewLine();

			
			if (ImGui::CollapsingHeader("Sky stuff",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{

				programData.skyBoxLoaderAndDrawer.skyConfig.a1;

				ImGui::ColorEdit3("Sky", &programData.skyBoxLoaderAndDrawer.skyConfig.a1[0]);
				ImGui::ColorEdit3("Ground", &programData.skyBoxLoaderAndDrawer.skyConfig.a2[0]);
				ImGui::SliderFloat("Density", &programData.skyBoxLoaderAndDrawer.skyConfig.g, 0, 1);
				// wgpuWorld re-bakes the skies when these change.

			}

			if (ImGui::CollapsingHeader("Load Save Stuff",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{

				static char fileBuff[256] = RESOURCES_PATH "gameData/structures/test.structure";


				if (ImGui::Button("OPEN FILE DIALOGUE"))
				{
					ShowOpenFileDialog(0, fileBuff, sizeof(fileBuff),
						RESOURCES_PATH "gameData/structures/",
						".structure");
				}


				ImGui::InputText("File:", fileBuff, sizeof(fileBuff));

				if (ImGui::Button("Save structure"))
				{
					std::vector<unsigned char> data;
					data.resize(sizeof(StructureData) + 2 * sizeof(BlockType) * gameData.pointSize.x * gameData.pointSize.y * gameData.pointSize.z);

					StructureData *s = (StructureData *)data.data();

					s->sizeNotRotated = gameData.pointSize;
					s->unused = 0;

					for (int x = 0; x < gameData.pointSize.x; x++)
						for (int z = 0; z < gameData.pointSize.z; z++)
							for (int y = 0; y < gameData.pointSize.y; y++)
							{
								glm::ivec3 pos = gameData.point + glm::ivec3(x, y, z);

								auto rez = gameData.chunkSystem.getBlockSafe(pos.x, pos.y, pos.z);

								if (rez)
								{
									s->unsafeGet(x, y, z) = *rez;
									s->unsafeGet(x, y, z).lightLevel = 0;
								}
								else
								{
									s->unsafeGet(x, y, z) = {};
								}

							}
					sfs::writeEntireFile(s, data.size(), fileBuff);
				}

				if (ImGui::Button("Load structure"))
				{
					std::vector<char> data;
					if (sfs::readEntireFile(data, fileBuff) ==
						sfs::noError)
					{
						int rotation = 0;

						StructureData *s = (StructureData *)data.data();
						auto size = s->getSizeRotated(rotation);

						for (int x = 0; x < size.x; x++)
							for (int z = 0; z < size.z; z++)
								for (int y = 0; y < size.y; y++)
								{
									glm::ivec3 pos = gameData.point + glm::ivec3(x, y, z);

									Block block = s->unsafeGetRotated(x, y, z, rotation);
									block.rotate(rotation);
									

									//todo implement the bulk version...
									gameData.chunkSystem.placeBlockByClientForce(pos,
										block, gameData.undoQueue,
										gameData.lightSystem, gameData.entityManager);

								}

						gameData.pointSize = size;
					}


				}
			}


			ImGui::NewLine();

			// Milestone 11: the G-buffer's attachments and depth. The images
			// are WebGPU targets, top row first: default uvs, unlike the GL
			// images below.
			if (ImGui::CollapsingHeader("G-buffer",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{
				const ImVec2 display = ImGui::GetIO().DisplaySize;
				const ImVec2 size = {256, display.x > 0 ? 256 * display.y / display.x : 256};
				for (int i = 0; i < wgpuWorld::gBufferViewCountTotal(); i++)
				{
					ImGui::TextUnformatted(wgpuWorld::gBufferViewName(i));
					const uint32_t id = wgpuWorld::gBufferPreview(i);
					if (id) { ImGui::Image((ImTextureID)(intptr_t)id, size); }
				}
			}

			if (ImGui::CollapsingHeader("Filtered bloom color",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{
				ImGui::SliderFloat("Multiplier", &getShadingSettings().bloomMultiplier, 0, 7);
				ImGui::SliderFloat("Tresshold", &getShadingSettings().bloomTresshold, 0.0001, 10);
			}

			if (ImGui::CollapsingHeader("Chunk system",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{

				static int blockSize = 25;

				ImGui::SliderInt("Size", &blockSize, 10, 100);

				ImVec4 colNotLoaded = {0.2f,0.2f,0.2f,1.f};
				ImVec4 colLoaded = {0.2f,0.9f,0.2f,1.f};
				ImVec4 colCulled = {0.4f,0.1f,0.1f,1.f};
				ImVec4 colLoadedRebakingTransparency = {0.2f,0.4f,1.0f,1.f};
				ImVec4 colLoadedButNotBaked = {0.5f,0.5f,0.2f,1.f};
				ImVec4 colrequested = {0.2f,0.2f,0.9f,1.f};

				if (ImGui::Button("Drop all chunks"))
				{
					gameData.chunkSystem.dropAllChunks(true);
				}
				
				ImGui::ColorButton("##1", colNotLoaded, ImGuiColorEditFlags_NoInputs, ImVec2(25, 25));
				ImGui::SameLine();
				ImGui::Text("Not loaded."); 

				ImGui::ColorButton("##3", colLoadedButNotBaked, ImGuiColorEditFlags_NoInputs, ImVec2(25, 25));
				ImGui::SameLine();
				ImGui::Text("Loaded not baked");

				ImGui::ColorButton("##4", colLoadedRebakingTransparency, ImGuiColorEditFlags_NoInputs, ImVec2(25, 25));
				ImGui::SameLine();
				ImGui::Text("Rebaking transparency");

				ImGui::ColorButton("##5", colCulled, ImGuiColorEditFlags_NoInputs, ImVec2(25, 25));
				ImGui::SameLine();
				ImGui::Text("Culled (but loaded)");

				ImGui::ColorButton("##6", colLoaded, ImGuiColorEditFlags_NoInputs, ImVec2(25, 25));
				ImGui::SameLine();
				ImGui::Text("Loaded!");

				ImGui::Separator();

				for (int z = 0; z < gameData.chunkSystem.squareSize; z++)
					for (int x = 0; x < gameData.chunkSystem.squareSize; x++)
					{

						auto c = gameData.chunkSystem.getChunksInMatrixSpaceUnsafe(x, z);

						auto currentColor = colNotLoaded;

						if (c != nullptr)
						{
							if (c->isCulled())
							{
								currentColor = colCulled;
							}
							else if (c->isDirty())
							{
								currentColor = colLoadedButNotBaked;
							}
							else if(c->isDirtyTransparency())
							{
								currentColor = colLoadedRebakingTransparency;
							}
							else
							{
								currentColor = colLoaded;
							}

						}

						if (x > 0)
							ImGui::SameLine();

						ImGui::PushID(z * gameData.chunkSystem.squareSize + x);
						if (ImGui::ColorButton("##chunkb", currentColor,
							ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoTooltip
							, ImVec2(blockSize, blockSize)))
						{

						}
						ImGui::PopID();


					}

			}

			ImGui::Checkbox("Z pre pass",
				&programData.renderer.zprepass);

			bool shaders = programData.renderer.shadingSettings.shaders;
			ImGui::Checkbox("Shaders",
				&shaders);
			programData.renderer.shadingSettings.shaders = shaders;

			ImGui::Checkbox("Frustum culling",
				&programData.renderer.frustumCulling);

			ImGui::Checkbox("SSAO",
				&programData.renderer.ssao);
			//ImGui::Checkbox("Water Refraction",
			//	&programData.renderer.waterRefraction);
			
			ImGui::Checkbox("FXAA",
				&getShadingSettings().FXAA);

			if (ImGui::CollapsingHeader("Music ",
				ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_FramePadding))
			{
				
				if (ImGui::Button("Play random night music"))
				{
					AudioEngine::playRandomNightMusic();
				}

				if (ImGui::Button("Play sound"))
				{
					AudioEngine::playSound(AudioEngine::toolBreakingStone, 1);
				}

				if (ImGui::Button("Play sound2"))
				{
					AudioEngine::playSound(AudioEngine::grass, 1);
				}
			}


			
			
		}
		ImGui::End();


		const bool profilerOpen = ImGui::Begin("Profiler", nullptr, debugWindowFlags);
		keepDebugWindowOffClientControl(0);
		if (profilerOpen)
		{
			ImGui::Text("profiler");
			ImGui::Text("fps: %d", programData.currentFps);

			gameData.gameplayFrameProfiler.displayPlot("Gameplay Frame");

		}
		ImGui::End();
		ImGui::PopStyleColor();



		frameTrace::end(frameTrace::imgui); gameData.gameplayFrameProfiler.endSubProfile("imgui");
	}
#endif
#pragma endregion

	auto hitStatus = gameData.battleUI.update(*player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr),
		gameData.currentItemSelected, stopMainInput, programData.ui,
		gameData.rng, deltaTime);

	if (hitStatus.hit)
	{
		//std::cout << "Corectness: " << hitStatus.hitCorectness << "\n";
		//std::cout << "Bonus Crit: " << hitStatus.bonusCritChance << "\n";

		if (targetedEntity && !stopMainInput && hitStatus.hitCorectness > 0)
		{

			auto weaponStats = player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr)->
				getWeaponStats();

			if (entityHitDistance <= weaponStats.range)
			{
				//check if not creative player
				bool isCreativePlayer = 0;

				if (getEntityTypeFromEID(targetedEntity) == EntityType::player)
				{
					auto f = gameData.entityManager.players.find(targetedEntity);
					if (f != gameData.entityManager.players.end())
					{
						//todo is creative
						//if(f->second.entity)
					}

				}

				if (!isCreativePlayer)
				{
					//std::cout << "Attack! ";

					attackEntity(targetedEntity, gameData.currentItemSelected,
						gameData.c.viewDirection, hitStatus);

					// Milestone G4: the impact table's hit on what it is made
					// of (flesh, or the dummies' straw).
					const int material = impact::getEntityMaterial(getEntityTypeFromEID(targetedEntity));
					if (material == impact::materialNone) { AudioEngine::playHitSound(); }
					impact::play(material,
						impact::getSource(*player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr)),
						impact::eventHit,
						cameraRayPos + glm::dvec3(gameData.c.viewDirection) * double(entityHitDistance),
						-gameData.c.viewDirection, 0);
				}

			};

		}
		else if (!targetedEntity && !stopMainInput && raycastBlock && hitStatus.hitCorectness > 0)
		{
			// Milestone G4: a weapon swung at a block: it does not mine, but
			// it strikes, with the block's sound and a few pieces.
			Item &weapon = *player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr);
			if (weapon.isWeapon() && raycastDist <= weapon.getWeaponStats().range)
			{
				const auto struckType = raycastBlock->getType();
				impact::play(impact::getBlockMaterial(struckType), impact::getSource(weapon), impact::eventHit,
					cameraRayPos + glm::dvec3(gameData.c.viewDirection) * double(std::max(raycastDist - 0.03f, 0.f)),
					-gameData.c.viewDirection, struckType);
			}
		}

	}

#pragma region ui

	ChestBlock *currentChestBlock = 0;
	if (isChest(gameData.interaction.block))
	{

		Chunk *c = 0;
		Block *b = gameData.chunkSystem.getBlockSafeAndChunk(gameData.interaction.blockInteractionPosition.x,
			gameData.interaction.blockInteractionPosition.y, gameData.interaction.blockInteractionPosition.z,
			c
		);

		if (!b || !c)
		{
			gameData.interaction = {};
			gameData.insideInventoryMenu = false;
		}
		else
		{
			if (b->getType() != gameData.interaction.block)
			{
				gameData.interaction = {};
				gameData.insideInventoryMenu = false;
			}
			else
			{
				glm::ivec3 pos = glm::ivec3{modBlockToChunk(gameData.interaction.blockInteractionPosition.x),
					gameData.interaction.blockInteractionPosition.y,
				modBlockToChunk(gameData.interaction.blockInteractionPosition.z)};
				currentChestBlock = c->blockData.getOrCreateChestBlock(pos.x, pos.y, pos.z);
			}
		}
	}


	int cursorSelected = -2;
	unsigned short selectedCreativeItem = 0;
	int craftedItemIndex = -1;

	if (gameData.killed)
	{
		gameData.entityManager.localPlayer.lastLife.life = 0;
		gameData.entityManager.localPlayer.life.life = 0;
	}

	if (!gameData.isInsideMapView)
	{

		if (gameData.interaction.blockInteractionType == InteractionTypes::structureBaseBlock)
		{
			if (programData.ui.renderBaseBlockUI(deltaTime, w, h, programData,
				gameData.interaction.baseBlockHolder, gameData.interaction.blockInteractionPosition,
				gameData.chunkSystem, gameData.undoQueue, gameData.lightSystem, gameData.entityManager))
			{

				auto block = gameData.chunkSystem.getBlockSafe(gameData.interaction.blockInteractionPosition.x, gameData.interaction.blockInteractionPosition.y,
					gameData.interaction.blockInteractionPosition.z);

				auto c = gameData.chunkSystem.
					getChunkSafeFromBlockPos(gameData.interaction.blockInteractionPosition.x,
					gameData.interaction.blockInteractionPosition.z);

				if (c && block)
				{
					auto blockData = c->blockData.getOrCreateBaseBlock(
						modBlockToChunk(gameData.interaction.blockInteractionPosition.x),
						gameData.interaction.blockInteractionPosition.y,
						modBlockToChunk(gameData.interaction.blockInteractionPosition.z));


					std::vector<unsigned char> vectorDataOriginal;
					blockData->formatIntoData(vectorDataOriginal);

					gameData.undoQueue.changedBlockDataEvent(gameData.interaction.blockInteractionPosition,
						*block, vectorDataOriginal);

					*blockData = gameData.interaction.baseBlockHolder;
					std::vector<unsigned char> vectorData;
					blockData->formatIntoData(vectorData);

					Packet_ClientChangeBlockData changeBlockData;
					changeBlockData.eventId = gameData.undoQueue.currentEventId;
					changeBlockData.blockDataHeader.blockType = BlockTypes::structureBase;
					changeBlockData.blockDataHeader.pos = gameData.interaction.blockInteractionPosition;
					changeBlockData.blockDataHeader.dataSize = vectorData.size();


					std::vector<unsigned char> finalPacet;
					finalPacet.resize(vectorData.size() + sizeof(changeBlockData));

					memcpy(finalPacet.data(), &changeBlockData, sizeof(changeBlockData));
					memcpy(finalPacet.data() + sizeof(changeBlockData),
						vectorData.data(), vectorData.size());

					sendPacket(getServer(), headerClientChangeBlockData, player.entityId,
						finalPacet.data(), finalPacet.size(), true, channelChunksAndBlocks);

				}

			}
		}
		else
		{
			programData.ui.renderGameUI(deltaTime, w, h, gameData.currentItemSelected,
				player.inventory, programData.blocksLoader, gameData.insideInventoryMenu,
				cursorSelected,  gameData.currentInventoryTab, 
				player.otherPlayerSettings.gameMode == OtherPlayerSettings::CREATIVE,
				selectedCreativeItem, player.life, programData, player, 
				gameData.craftingSlider, craftedItemIndex, gameData.showUI, gameData.interaction.block, currentChestBlock
			);
		}


	}
	else
	{

		gameData.mapEngine.update(programData, deltaTime, {posInt.x, posInt.z},
			gameData.chunkSystem, player.entity.position, gameData.c.viewDirection);

	}

#pragma endregion

	// Roadmap O16: where this frame was drawn from, for the frame trace (the
	// feet, and the yaw and pitch the debug info prints below).
	if (frameTrace::on())
	{
		const glm::vec3 view = gameData.c.viewDirection;
		float yaw = glm::degrees(std::atan2(-view.x, -view.z));
		if (yaw < 0) { yaw += 360.f; }
		const float pitch = glm::degrees(std::asin(glm::clamp(view.y, -1.f, 1.f)));
		const glm::dvec3 feet = player.entity.position;
		frameTrace::camera(feet.x, feet.y, feet.z, yaw, pitch);
	}

#pragma region debug info

	// What a bug report needs to find the place again: the world, where the
	// player is and faces, what they look at and hold, the light there, the
	// time and weather, and the line that puts a scripted run back here.
	// Command+F2 (or Ctrl+F2): a bug snapshot, this frame as drawn and the
	// debug info and settings beside it, in bugSnapshots/<date-time>/ in the
	// project (bugSnapshotFolder), for whoever fixes it to read.
	const bool takeSnapshot = platform::isKeyPressedOn(platform::Button::F2)
		&& (platform::isKeyHeld(platform::Button::Super) || platform::isKeyHeld(platform::Button::LeftCtrl));
	static std::string snapshotMessage;
	static float snapshotMessageTimer = 0;

	if ((gameData.showDebugInfo && gameData.showUI) || takeSnapshot)
	{
		auto &renderer2d = programData.ui.renderer2d;
		const glm::dvec3 feet = player.entity.position;
		const glm::ivec3 feetBlock = from3DPointToBlock(feet);
		const glm::vec3 view = gameData.c.viewDirection;
		auto format = [](const char *f, auto... a)
		{
			char buffer[256];
			std::snprintf(buffer, sizeof(buffer), f, a...);
			return std::string(buffer);
		};

		std::string world = getHostedWorldPath();
		if (auto slash = world.find_last_of("/\\"); slash != std::string::npos) { world = world.substr(slash + 1); }
		if (world.empty()) { world = "(joined a server)"; }

		// Yaw 0 toward -Z (north), 90 toward -X (west); pitch up positive.
		float yaw = glm::degrees(std::atan2(-view.x, -view.z));
		if (yaw < 0) { yaw += 360.f; }
		const float pitch = glm::degrees(std::asin(glm::clamp(view.y, -1.f, 1.f)));
		const char *compass = "north (-Z)";
		if (yaw >= 45 && yaw < 135) { compass = "west (-X)"; }
		else if (yaw >= 135 && yaw < 225) { compass = "south (+Z)"; }
		else if (yaw >= 225 && yaw < 315) { compass = "east (+X)"; }

		std::vector<std::string> lines;
		lines.push_back(format("World: %s   FPS: %d", world.c_str(), programData.currentFps));
		lines.push_back(format("XYZ: %.2f / %.2f / %.2f", feet.x, feet.y, feet.z));
		lines.push_back(format("Block: %d %d %d   Chunk: %d %d", feetBlock.x, feetBlock.y, feetBlock.z,
			divideChunk(feetBlock.x), divideChunk(feetBlock.z)));
		lines.push_back(format("Facing: %s   yaw %.1f  pitch %.1f", compass, yaw, pitch));
		if (raycastBlock)
		{
			lines.push_back(format("Looking at: %s at %d %d %d", Item(raycastBlock->getType()).getItemName().c_str(),
				rayCastPos.x, rayCastPos.y, rayCastPos.z));
		}
		{
			auto held = player.inventory.getItemFromIndex(gameData.currentItemSelected, nullptr);
			if (held && held->type) { lines.push_back("Holding: " + held->getItemName()); }
		}
		const glm::ivec3 eyeBlock = from3DPointToBlock(gameData.c.position);
		if (auto b = gameData.chunkSystem.getBlockSafe(eyeBlock.x, eyeBlock.y, eyeBlock.z))
		{
			lines.push_back(format("Light at eye: sky %d  block %d", (int)b->getSkyLight(), (int)b->getLight()));
		}
		{
			auto &clock = getClientWorldClock();
			const float dayTime = clock.dayTime();
			// 0 is sunrise (6:00), 0.25 noon.
			const float hours = std::fmod(dayTime * 24.f + 6.f, 24.f);
			lines.push_back(format("Time: day %d  %02d:%02d (%.3f)   Weather: %s",
				(int)(clock.worldSeconds / clock.dayLengthSeconds) + 1, (int)hours, (int)(std::fmod(hours, 1.f) * 60.f),
				dayTime, getWeatherName(clock.weather)));
		}
		lines.push_back(format("Repeat: OURCRAFT_WORLD=%s OURCRAFT_SPAWN=%d,%d,%d OURCRAFT_LOOK=%.1f,%.1f",
			world.c_str(), feetBlock.x, feetBlock.y, feetBlock.z, yaw, pitch));

		if (takeSnapshot)
		{
			std::time_t now = std::time(nullptr);
			char stamp[32] = {};
			std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", std::localtime(&now));
			const std::filesystem::path folder = bugSnapshotFolder() / stamp;
			std::error_code error;
			std::filesystem::create_directories(folder, error);

			std::ofstream info(folder / "info.txt");
			if (!error && info)
			{
				info << "ourCraft bug snapshot " << stamp << "\n";
				info << "Build: " << __DATE__ << " " << __TIME__ << "\n\n";
				for (auto &l : lines) { info << l << "\n"; }
				const glm::dvec3 eye = gameData.c.position;
				info << format("Camera: %.3f / %.3f / %.3f   view %.4f %.4f %.4f\n",
					eye.x, eye.y, eye.z, view.x, view.y, view.z);
				info << format("Window: %d x %d   UI shown: %d   debug info shown: %d\n",
					w, h, (int)gameData.showUI, (int)gameData.showDebugInfo);
				auto &clock = getClientWorldClock();
				info << format("Weather: %s -> %s, %.2f of the way (%.0f s to change)   day length %.0f s\n",
					getWeatherName(clock.weather), getWeatherName(clock.nextWeather), clock.transition,
					clock.secondsUntilChange, clock.dayLengthSeconds);
				auto &g = getShadingSettings();
				info << format("Settings: view distance %d  shadows %d  tonemapper %d  PBR %d  lights %d (max %d)"
					"  bloom %d  SSR %d  FXAA %d  water %d  LOD %d  CRT %d (%d)  screen effects %d  PSX look %d"
					"  grass %d (detail %d, reach %.0f, shadows %d, sway %d, style %d)\n",
					viewDistanceInEffect(), g.shadows, g.tonemapper, g.PBR, g.useLights, g.maxLights, g.bloom, g.SSR,
					(int)g.FXAA, g.waterType, lodStrengthInEffect(), g.crt, g.crtIntensity, g.screenEffects, g.psxLook,
					g.grassBlades, grassDetailInEffect(), programData.renderer.grassRadius, g.grassShadows, g.grassSway, g.grassStyle);
				// The Meadow work's settings (roadmap M3, M6, M7), on a line of
				// their own: the line above is near format's 256 characters.
				info << format("Grass: flowers %d  far cards %d  sun glow %d  bands %d  steady blades %d  painted far %d  turf %d  psx average %d  taa %d  dof %d\n",
					g.grassFlowers, g.grassFarCards, g.grassSunGlow, g.grassBands, g.grassSteadyBlades, g.grassFarPaint,
					g.grassTurf, g.psxAverage, g.taa, g.depthOfField);
				info.close();

				wgpuWindow::requestScreenshot((folder / "frame.png").string());
				snapshotMessage = "Bug snapshot saved: bugSnapshots/" + std::string(stamp);
				std::cout << "Bug snapshot: " << folder.string() << "\n";
			}
			else
			{
				snapshotMessage = "Bug snapshot: could not write " + folder.string();
				std::cout << snapshotMessage << "\n";
			}
			snapshotMessageTimer = 3;
		}

		// Sized to the window; a dark box behind so it reads on snow or sky.
		if (gameData.showDebugInfo && gameData.showUI)
		{
			const float size = glm::clamp(h / 40.f, 14.f, 36.f);
			const float lineHeight = size * 1.15f;
			float width = 0;
			for (auto &l : lines) { width = std::max(width, renderer2d.getTextSize(l.c_str(), programData.ui.font, size, 3, 0).x); }
			const float margin = size * 0.4f;
			renderer2d.renderRectangle({0, 0, width + margin * 2, lineHeight * lines.size() + margin * 2}, {0, 0, 0, 0.55f});
			for (int i = 0; i < (int)lines.size(); i++)
			{
				renderer2d.renderText({margin, margin + lineHeight * (i + 0.8f)}, lines[i].c_str(), programData.ui.font,
					Colors_White, size, 3, 0, false, {0, 0, 0, 0});
			}
		}
	}

	// The snapshot's note, from the frame after it (the saved frame is
	// without it), for a few seconds.
	if (snapshotMessageTimer > 0 && !takeSnapshot)
	{
		snapshotMessageTimer -= deltaTime;
		auto &renderer2d = programData.ui.renderer2d;
		const float size = glm::clamp(h / 40.f, 14.f, 36.f);
		const float width = renderer2d.getTextSize(snapshotMessage.c_str(), programData.ui.font, size, 3, 0).x;
		const glm::vec2 at = {(w - width) / 2.f, h * 0.8f}; // above the hotbar
		renderer2d.renderRectangle({at.x - size * 0.4f, at.y - size, width + size * 0.8f, size * 1.5f}, {0, 0, 0, 0.55f});
		renderer2d.renderText(at, snapshotMessage.c_str(), programData.ui.font, Colors_White, size, 3, 0, false, {0, 0, 0, 0});
	}

#pragma endregion

#pragma region chat

	if (!stopMainInput || gameData.isInsideChat)
	{
		if (platform::isKeyReleased(platform::Button::Enter) && !gameData.isInsideChat)
		{
			gameData.isInsideChat = true;
			gameData.chatBufferPosition = 0;
			memset(gameData.chatBuffer, 0, sizeof(gameData.chatBuffer));
		}

		if (platform::isKeyReleased(platform::Button::SlashQuestionMark) && !gameData.isInsideChat)
		{
			gameData.isInsideChat = true;
			gameData.chatBufferPosition = 1;
			memset(gameData.chatBuffer, 0, sizeof(gameData.chatBuffer));
			gameData.chatBuffer[0] = '/';
		}

		if (gameData.isInsideChat)
		{

			auto typedInput = platform::getTypedInput();
			for (auto c : typedInput)
			{

				if (c == '\b')
				{
					if (gameData.chatBufferPosition > 0)
					{
						gameData.chatBufferPosition--;
						gameData.chatBuffer[gameData.chatBufferPosition] = 0;
					}

				}
				else
				if (gameData.chatBufferPosition < sizeof(gameData.chatBuffer) - 1)
				{
					if (c != '\n')
					{
						gameData.chatBuffer[gameData.chatBufferPosition] = c;
						gameData.chatBufferPosition++;
					}
				}
				else
				{
					
				}
			}
			gameData.chatBuffer[gameData.chatBufferPosition] = 0;


			auto &renderer = programData.ui.renderer2d;
			glui::Frame f({0, 0, renderer.windowW, renderer.windowH});
			
			auto box = glui::Box().xLeft().yBottom(-20).xDimensionPercentage(1.f).yDimensionPixels(65)();

			int startPos = gameData.chatBufferPosition;
			{
				float advance = 10; //adding the padding
				for (int i = gameData.chatBufferPosition - 1; i >= 0; i--)
				{
					advance = renderer.getTextSize(gameData.chatBuffer + i, 
						programData.ui.font, 1).x + 10;

					if (advance <= box.z)
					{
						startPos = i;
					}
					else
					{
						break;
					}
				}
			}

			{

				renderer.renderRectangle(box, {0.1,0.1,0.1,0.6});

				if (startPos < gameData.chatBufferPosition)
				{
					renderer.renderText({10, box.y + box.w - 10}, gameData.chatBuffer + startPos,
						programData.ui.font, Colors_White, 64, 4, 0, false);
				}

			}

			if (platform::isKeyReleased(platform::Button::Enter) && 
				gameData.chatBufferPosition)
			{

				// /settings, /saveall and /loadall are the player's own
				// settings: handled here, never sent to the server.
				std::string reply;
				if (handleSettingsChatCommand(programData, gameData.chatBuffer, reply))
				{
					gameData.chat.push_front(reply);
					gameData.chatStayOnTimer = 5;
				}
				else
				{
					sendPacket(getServer(), headerSendChat, player.entityId,
						gameData.chatBuffer, gameData.chatBufferPosition+1, true, channelHandleConnections);
				}
				gameData.chatBufferPosition = 0;
				memset(gameData.chatBuffer, 0, sizeof(gameData.chatBuffer));

				gameData.isInsideChat = false;
			}


		}


		//other chat messages
		if(gameData.chatStayOnTimer || gameData.isInsideChat)
		{

			while (gameData.chat.size() > 10)
			{
				gameData.chat.pop_back();
			}

			auto &renderer = programData.ui.renderer2d;
			glui::Frame f({0, 0, renderer.windowW, renderer.windowH});

			auto box = glui::Box().xLeft().yTop().xDimensionPercentage(0.75f).yDimensionPixels(renderer.windowH - 100)();
			

			//determine how many lines we can fit
			float textSize = 65;
			float textPos = box.y + box.w;
			float textPosCopy = textPos;
			float boxDimension = 0;
			for (auto &c : gameData.chat)
			{
				if (textPos < 0)
				{
					break;
				}
				
				//renderer.renderText({0, textPos}, c.c_str(), programData.ui.font,
				//	Colors_White, 1, 64, 3, false);

				textPos -= textSize;
				boxDimension += textSize;
			}

			if (boxDimension)
			{
				box.y = std::max(textPos, 0.f);
				box.w = std::min((float)box.y, boxDimension) + 10; //we add just a little padding
				renderer.renderRectangle(box, {0.1,0.1,0.1,0.6});

				for (auto &c : gameData.chat)
				{
					if (textPosCopy < 0)
					{
						break;
					}

					renderer.renderText({0, textPosCopy}, c.c_str(), programData.ui.font,
						Colors_White, 64, 3, 0, false);

					textPosCopy -= textSize;
				}

			};


			if (gameData.isInsideChat)
			{
				gameData.chatStayOnTimer = 0;
			}
			else
			{
				gameData.chatStayOnTimer -= deltaTime;
				if (gameData.chatStayOnTimer < 0) { gameData.chatStayOnTimer = 0; }
			}
		}

	}


#pragma endregion


#pragma region crafting

	if (gameData.insideInventoryMenu)
	{
		
		if (craftedItemIndex >= 0)
		{

			if (platform::isLMousePressed())
			{
				
				if (recepieExists(craftedItemIndex))
				{

					auto recepie = getRecepieFromIndexUnsafe(craftedItemIndex);


					if (canItemBeCrafted(recepie, player.inventory))
					{

						if (canItemBeMovedToAndMoveIt(recepie.result,
							*player.inventory.getItemFromIndex(PlayerInventory::CURSOR_INDEX, nullptr)))
						{
							Packet_ClientCraftedItem packet;
							packet.recepieIndex = craftedItemIndex;
							packet.to = PlayerInventory::CURSOR_INDEX;
							packet.revisionNumber = player.inventory.revisionNumber;

							sendPacket(getServer(), headerClientCraftedItem, player.entityId,
								&packet, sizeof(packet), true, channelChunksAndBlocks);


							craftItemUnsafe(recepie, player.inventory);

						}

						

					};

				}

			}

		}


	}


#pragma endregion

	//std::cout << cursorSelected << "\n";


#pragma region move items in inventory
	if (gameData.insideInventoryMenu && !gameData.escapePressed)
	{




		//pickup blocks or items from the creative inventory
		if (selectedCreativeItem)
		{

			if (!player.inventory.heldInMouse.type)
			{
				if (platform::isLMousePressed())
				{
					Item item = itemCreator(selectedCreativeItem);
					
					if (platform::isKeyHeld(platform::Button::LeftCtrl))
					{
						item.counter = item.getStackSize();
					}

					//todo force overwrite item with metadata here!
					forceOverWriteItem(player.inventory, currentChestBlock, PlayerInventory::CURSOR_INDEX,
						item);

					player.inventory.heldInMouse = item;
				}
			}

		}
		else
		{
			static std::bitset<128> rightClickedThisClick = 0;

			if (platform::isLMousePressed())
			{
				//crafting
				//

				//grab items
				if (cursorSelected >= 0)
				{
					Item *selected = player.inventory.getItemFromIndex(cursorSelected, currentChestBlock);
					Item *cursor = &player.inventory.heldInMouse;

					if (selected && selected != cursor)
					{

						if (cursor->type == 0)
						{
							//grab
							grabItem(player.inventory, currentChestBlock, cursorSelected, PlayerInventory::CURSOR_INDEX);
						}
						else
						{
							//place
							if (!placeItem(player.inventory, currentChestBlock, PlayerInventory::CURSOR_INDEX, cursorSelected))
							{
								//swap
								swapItems(player.inventory, currentChestBlock, cursorSelected, PlayerInventory::CURSOR_INDEX);
							}

						}

					}
				}
			}
			else if (platform::isRMousePressed())
			{

				rightClickedThisClick.reset();


				if (cursorSelected >= 0)
				{
					Item *selected = player.inventory.getItemFromIndex(cursorSelected, currentChestBlock);
					Item *cursor = &player.inventory.heldInMouse;

					if (cursor->type != 0)
					{
						//place one
						if (placeItem(player.inventory, currentChestBlock, PlayerInventory::CURSOR_INDEX, cursorSelected, 1))
						{
							rightClickedThisClick[cursorSelected] = true;
						}

					}
					else
					{

						//grab
						grabItem(player.inventory, currentChestBlock, cursorSelected,
							PlayerInventory::CURSOR_INDEX, selected->counter / 2);

						//don't place it again lol
						rightClickedThisClick[cursorSelected] = true;
					}


				}



			}
			else if (platform::isRMouseHeld())
			{

				//right click held place items
				if (cursorSelected >= 0 && !rightClickedThisClick[cursorSelected])
				{
					Item *selected = player.inventory.getItemFromIndex(cursorSelected, currentChestBlock);
					Item *cursor = &player.inventory.heldInMouse;

					if (cursor->type != 0)
					{
						//place one
						if (placeItem(player.inventory, currentChestBlock, PlayerInventory::CURSOR_INDEX, cursorSelected, 1))
						{
							rightClickedThisClick[cursorSelected] = true;
						}

					}
				}


			}

			//outside borders
			if (cursorSelected == -1)
			{

				if (platform::isLMousePressed())
				{
					gameData.entityManager.dropItemByClient(
						gameData.entityManager.localPlayer.entity.position,
						PlayerInventory::CURSOR_INDEX, gameData.undoQueue, gameData.c.viewDirection * 5.f,
						gameData.serverTimer, player.inventory, 0);
				}
				else if (platform::isRMousePressed())
				{
					gameData.entityManager.dropItemByClient(
						gameData.entityManager.localPlayer.entity.position,
						PlayerInventory::CURSOR_INDEX, gameData.undoQueue, gameData.c.viewDirection * 5.f,
						gameData.serverTimer, player.inventory, 1);
				}

			}
		}

		
		

	}

	//close inventory, drop the item held in mouse
	if (!gameData.insideInventoryMenu)
	{
		auto &itemHeld = player.inventory.heldInMouse;

		if (itemHeld.type)
		{


			for (int i = PlayerInventory::INVENTORY_CAPACITY-1; i >=0 ; i--)
			{
				auto &slot = *player.inventory.getItemFromIndex(i, 0);

				if (slot.type == 0)
				{
					swapItems(player.inventory, currentChestBlock, i, PlayerInventory::CURSOR_INDEX);
					break;
				}else
				if (areItemsTheSame(itemHeld, slot))
				{
					placeItem(player.inventory, currentChestBlock, PlayerInventory::CURSOR_INDEX, i);
				}

				if (itemHeld.counter == 0) { break; }

			}

			if (itemHeld.counter != 0)
			{
				gameData.entityManager.dropItemByClient(
					gameData.entityManager.localPlayer.entity.position,
					PlayerInventory::CURSOR_INDEX, gameData.undoQueue, gameData.c.viewDirection * 5.f,
					gameData.serverTimer, player.inventory, 0);
			}

			

		}
	}

	player.inventory.sanitize();

#pragma endregion


#pragma region esc manu

	bool justPressedEsc = 0;
	if (gameData.insideInventoryMenu)
	{
		if (platform::isKeyReleased(platform::Button::Escape))
		{
			exitInventoryMenu();
		}
	}
	else if (gameData.isInsideMapView)
	{
		if (platform::isKeyReleased(platform::Button::Escape))
		{
			// The textures are released next frame (see the M key above).
			gameData.isInsideMapView = false;
		}
	}
	else if (gameData.isInsideChat)
	{
		if (platform::isKeyReleased(platform::Button::Escape))
		{
			gameData.isInsideChat = false;
			gameData.chatBufferPosition = 0;
			memset(gameData.chatBuffer, 0, sizeof(gameData.chatBuffer));
		}
	}
	else if (gameData.interaction.blockInteractionType)
	{
		if (platform::isKeyReleased(platform::Button::Escape))
		{
			exitInventoryMenu();
		}
	}
	else if (colorCorrection::panelOpen())
	{
		if (platform::isKeyReleased(platform::Button::Escape))
		{
			colorCorrection::closePanel();
		}
	}
	else if (grassBench::panelOpen())
	{
		if (platform::isKeyReleased(platform::Button::Escape))
		{
			grassBench::closePanel();
		}
	}
	else
	{
		if (platform::isKeyReleased(platform::Button::Escape) && !gameData.escapePressed)
		{
			gameData.escapePressed = !gameData.escapePressed;
			justPressedEsc = true;
		}
	}

	if (gameData.killed)
	{
		programData.ui.renderer2d.renderRectangle({0,0, w,h}, {0.1,0,0,0.6});
	}

	if (gameData.escapePressed)
	{


		programData.ui.menuRenderer.Begin(2);
		programData.ui.menuRenderer.SetAlignModeFixedSizeWidgets({0,150});


		//if we are not in the tonemapping section...
		bool dontDarkenScreen = 0;
		for (auto &s : programData.ui.menuRenderer.internal.allMenuStacks
			[programData.ui.menuRenderer.internal.currentId])
		{
			if (s == "Color post processing")
			{
				
				dontDarkenScreen = true;
				break;
			}
		}

		if (!dontDarkenScreen)
		{
			programData.ui.renderer2d.renderRectangle({0,0,programData.ui.renderer2d.windowW,
				programData.ui.renderer2d.windowH}, {0,0,0,0.5});
		};


		programData.ui.renderer2d.renderText({150,50},
			("fps: " + std::to_string(programData.currentFps)).c_str(), programData.ui.font, Colors_Gray, 64.f * 0.75f);



		programData.ui.menuRenderer.Text("Game Menu", Colors_White);

		if (programData.ui.menuRenderer.Button("Back to Game", Colors_Gray, programData.ui.buttonTexture))
		{
			gameData.escapePressed = false;
		}

		displaySettingsMenuButton(programData);

		displaySkinSelectorMenuButton(programData);

		if (programData.ui.menuRenderer.Button("Exit", Colors_Gray, programData.ui.buttonTexture))
		{
			terminate = true;
		}

		programData.ui.menuRenderer.End();

		if (programData.ui.menuRenderer.internal.allMenuStacks[2].size() == 0 && 
			platform::isKeyReleased(platform::Button::Escape) && !justPressedEsc)
		{
			gameData.escapePressed = false;
		}

	}
	else if(gameData.killed)
	{
		programData.ui.menuRenderer.Begin(3);
		programData.ui.menuRenderer.SetAlignModeFixedSizeWidgets({0,150});

		programData.ui.menuRenderer.Text("You died :(", Colors_White);

		if (programData.ui.menuRenderer.Button("Respawn", Colors_Gray, programData.ui.buttonTexture))
		{
			sendPacket(getServer(), headerClientWantsToRespawn, player.entityId,
				0, 0, true, channelChunksAndBlocks);
		}

		if (programData.ui.menuRenderer.Button("Exit", Colors_Gray, programData.ui.buttonTexture))
		{
			terminate = true;
		}

		programData.ui.menuRenderer.End();
	}

	platform::showMouse(gameData.escapePressed || gameData.insideInventoryMenu ||
		gameData.killed || gameData.isInsideMapView || gameData.interaction.blockInteractionType
		|| colorCorrection::panelOpen() || grassBench::panelOpen());


#pragma endregion


	//reset stuff
	gameData.justDamaged = false;


	//updateviewdistance changeviewdistance updaterenderdistance
	gameData.chunkSystem.changeRenderDistance(viewDistanceSetting() * 2, true);


	gameData.gameplayFrameProfiler.endFrame();
	gameData.gameplayFrameProfiler.startFrame();
	gameData.gameplayFrameProfiler.startSubProfile("swap chain and others");



	if (terminate)
	{
		return false;
	}

	return true;
}

void closeGameLogic()
{
	printChunkBakeStats(); // optimization roadmap O0
	gameData.chunkSystem.cleanup(false);
	gameData.currentSkinTexture.cleanup();
	gameData.entityManager.cleanup();
	
	gameData.mapEngine.close();
	postModifiers::clear();
	debris::clear();

	//free all resources
	gameData.clearData();
	threadPoolForChunkBaking.cleanup();
	stopAsyncChunkBaking(); // O1: after the chunks are dropped (their jobs cancelled)
	AudioEngine::stopAllMusicAndSounds();

}