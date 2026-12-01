#include <rendering/debris.h>
#include <rendering/postModifiers.h>
#include "rendering/renderer.h"
#include "rendering/colorCorrection.h"
#include "rendering/wgpuWorld.h"
#include <rendering/waterRipples.h>
#include <rendering/snowCover.h>
#include <rendering/waterWaves.h>
#include <gameplay/physics.h>
#include <ctime>
#include <chrono>
#include "blocks.h"
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <glm/gtx/transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <blocksLoader.h>
#include <chunkSystem.h>
#include <gamePlayLogic.h>
#include <iostream>
#include <cstring>
#include <string>
#include <utility>
#include <platformTools.h>
#include <gameplay/entityManagerClient.h>
#include <rendering/frustumCulling.h>
#include <rendering/model.h>
#include <lightSystem.h>
#include <rendering/renderSettings.h>
#include <vector>
#include <algorithm>
#include <biome.h>
#include <gameplay/precipitation.h>
#include <metrics.h>

#include <imgui-docking/imgui/imgui.h>

float vertexDataOriginal[] = {
	//front
	0.5, 0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	0.5, -0.5, 0.5,
	0.5, 0.5, 0.5,

	//back
	-0.5, -0.5, -0.5,
	-0.5, 0.5, -0.5,
	0.5, 0.5, -0.5,
	0.5, 0.5, -0.5,
	0.5, -0.5, -0.5,
	-0.5, -0.5, -0.5,

	//top
	-0.5, 0.5, -0.5,
	-0.5, 0.5, 0.5,
	0.5, 0.5, 0.5,
	0.5, 0.5, 0.5,
	0.5, 0.5, -0.5,
	-0.5, 0.5, -0.5,

	//bottom
	0.5, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, -0.5,
	-0.5, -0.5, -0.5,
	0.5, -0.5, -0.5,
	0.5, -0.5, 0.5,

	//left
	-0.5, -0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, 0.5, -0.5,
	-0.5, 0.5, -0.5,
	-0.5, -0.5, -0.5,
	-0.5, -0.5, 0.5,

	//right
	0.5, 0.5, -0.5,
	0.5, 0.5, 0.5,
	0.5, -0.5, 0.5,
	0.5, -0.5, 0.5,
	0.5, -0.5, -0.5,
	0.5, 0.5, -0.5,
};

float vertexUVOriginal[] = {
	//front
	1, 1,
	0, 1,
	0, 0,
	0, 0,
	1, 0,
	1, 1,

	//back
	0, 0,
	0, 1,
	1, 1,
	1, 1,
	1, 0,
	0, 0,

	//top
	1, 1,
	0, 1,
	0, 0,
	0, 0,
	1, 0,
	1, 1,

	//bottom
	1, 1,
	0, 1,
	0, 0,
	0, 0,
	1, 0,
	1, 1,

	//left
	1, 0,
	1, 1,
	0, 1,
	0, 1,
	0, 0,
	1, 0,

	//right
	1, 1,
	0, 1,
	0, 0,
	0, 0,
	1, 0,
	1, 1,
};

float vertexData[] = {
	//front
	0.5, 0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, -0.5, 0.5,
	0.5, -0.5, 0.5,

	//back
	-0.5, -0.5, -0.5,
	-0.5, 0.5, -0.5,
	0.5, 0.5, -0.5,
	0.5, -0.5, -0.5,

	//top
	-0.5, 0.5, -0.5,
	-0.5, 0.5, 0.5,
	0.5, 0.5, 0.5,
	0.5, 0.5, -0.5,

	//bottom
	0.5, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, -0.5,
	0.5, -0.5, -0.5,

	//left
	-0.5, -0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, 0.5, -0.5,
	-0.5, -0.5, -0.5,

	//right
	0.5, 0.5, -0.5,
	0.5, 0.5, 0.5,
	0.5, -0.5, 0.5,
	0.5, -0.5, -0.5,

	//grass
	0.5, 0.5, 0.5,
	-0.5, 0.5, -0.5,
	-0.5, -0.5, -0.5,
	0.5, -0.5, 0.5,

	-0.5, -0.5, -0.5,
	-0.5, 0.5, -0.5,
	0.5, 0.5, 0.5,
	0.5, -0.5, 0.5,

	-0.5, 0.5, 0.5,
	0.5, 0.5, -0.5,
	0.5, -0.5, -0.5,
	-0.5, -0.5, 0.5,

	-0.5, -0.5, 0.5,
	0.5, -0.5, -0.5,
	0.5, 0.5, -0.5,
	-0.5, 0.5, 0.5,
	
#pragma region leaves

	//moving leaves
	//front
	0.5, 0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, -0.5, 0.5,
	0.5, -0.5, 0.5,

	//back
	-0.5, -0.5, -0.5,
	-0.5, 0.5, -0.5,
	0.5, 0.5, -0.5,
	0.5, -0.5, -0.5,

	//top
	-0.5, 0.5, -0.5,
	-0.5, 0.5, 0.5,
	0.5, 0.5, 0.5,
	0.5, 0.5, -0.5,

	//bottom
	0.5, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, -0.5,
	0.5, -0.5, -0.5,

	//left
	-0.5, -0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, 0.5, -0.5,
	-0.5, -0.5, -0.5,

	//right
	0.5, 0.5, -0.5,
	0.5, 0.5, 0.5,
	0.5, -0.5, 0.5,
	0.5, -0.5, -0.5,
#pragma endregion

#pragma region torch and water

	//torch
	//front
	0.0625, 0.125, 0.0625,
	-0.0625, 0.125, 0.0625,
	-0.0625, -0.5, 0.0625,
	0.0625, -0.5, 0.0625,

	//back
	-0.0625, -0.5, -0.0625,
	-0.0625, 0.125, -0.0625,
	0.0625, 0.125, -0.0625,
	0.0625, -0.5, -0.0625,

	//top
	-0.0625, 0.125, -0.0625,
	-0.0625, 0.125, 0.0625,
	0.0625, 0.125, 0.0625,
	0.0625, 0.125, -0.0625,

	//bottom
	0.0625, -0.5, 0.0625,
	-0.0625, -0.5, 0.0625,
	-0.0625, -0.5, -0.0625,
	0.0625, -0.5, -0.0625,

	//left
	-0.0625, -0.5, 0.0625,
	-0.0625, 0.125, 0.0625,
	-0.0625, 0.125, -0.0625,
	-0.0625, -0.5, -0.0625,

	//right
	0.0625, 0.125, -0.0625,
	0.0625, 0.125, 0.0625,
	0.0625, -0.5, 0.0625,
	0.0625, -0.5, -0.0625,

	//water
	//front
	0.5, 0.375, 0.5,
	-0.5, 0.375, 0.5,
	-0.5, -0.5, 0.5,
	0.5, -0.5, 0.5,

	//back
	-0.5, -0.5, -0.5,
	-0.5, 0.375, -0.5,
	0.5, 0.375, -0.5,
	0.5, -0.5, -0.5,

	//top
	-0.5, 0.375, -0.5,
	-0.5, 0.375, 0.5,
	0.5, 0.375, 0.5,
	0.5, 0.375, -0.5,

	//bottom
	0.5, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, -0.5,
	0.5, -0.5, -0.5,

	//left
	-0.5, -0.5, 0.5,
	-0.5, 0.375, 0.5,
	-0.5, 0.375, -0.5,
	-0.5, -0.5, -0.5,

	//right
	0.5, 0.375, -0.5,
	0.5, 0.375, 0.5,
	0.5, -0.5, 0.5,
	0.5, -0.5, -0.5,

	//water taller down
	//front
	0.5, 0.375, 0.5,
	-0.5, 0.375, 0.5,
	-0.5, -0.625, 0.5,
	0.5, -0.625, 0.5,

	//back
	-0.5, -0.625, -0.5,
	-0.5, 0.375, -0.5,
	0.5, 0.375, -0.5,
	0.5, -0.625, -0.5,

	//left
	-0.5, -0.625, 0.5,
	-0.5, 0.375, 0.5,
	-0.5, 0.375, -0.5,
	-0.5, -0.625, -0.5,

	//right
	0.5, 0.375, -0.5,
	0.5, 0.375, 0.5,
	0.5, -0.625, 0.5,
	0.5, -0.625, -0.5,


	//water taller down and up
	//front
	0.5, 0.5, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, -0.625, 0.5,
	0.5, -0.625, 0.5,

	//back
	-0.5, -0.625, -0.5,
	-0.5, 0.5, -0.5,
	0.5, 0.5, -0.5,
	0.5, -0.625, -0.5,

	//left
	-0.5, -0.625, 0.5,
	-0.5, 0.5, 0.5,
	-0.5, 0.5, -0.5,
	-0.5, -0.625, -0.5,

	//right
	0.5, 0.5, -0.5,
	0.5, 0.5, 0.5,
	0.5, -0.625, 0.5,
	0.5, -0.625, -0.5,
#pragma endregion

#pragma region stairs

	//half bottom
		//front
		0.5, 0.0, 0.5,
		-0.5, 0.0, 0.5,
		-0.5, -0.5, 0.5,
		0.5, -0.5, 0.5,

		//back
		-0.5, -0.5, -0.5,
		-0.5, 0.0, -0.5,
		0.5, 0.0, -0.5,
		0.5, -0.5, -0.5,

		//left
		-0.5, -0.5, 0.5,
		-0.5, 0.0, 0.5,
		-0.5, 0.0, -0.5,
		-0.5, -0.5, -0.5,

		//right
		0.5, 0.0, -0.5,
		0.5, 0.0, 0.5,
		0.5, -0.5, 0.5,
		0.5, -0.5, -0.5,

	//top corner piece
	//front left side
		-0.5, 0.0, 0,
		-0.5, 0.5, 0,
		-0.5, 0.5, -0.5,
		-0.5, 0.0, -0.5,

	//front right side
		0.5, 0.5, -0.5,
		0.5, 0.5, 0,
		0.5, 0.0, 0,
		0.5, 0.0, -0.5,

	//front left side
		-0.5, 0.0, 0.5,
		-0.5, 0.5, 0.5,
		-0.5, 0.5, 0,
		-0.5, 0.0, 0,

		//front right side
		0.5, 0.5, 0,
		0.5, 0.5, 0.5,
		0.5, 0.0, 0.5,
		0.5, 0.0, 0,

	//side
		0, 0.5, 0.5,
		-0.5, 0.5, 0.5,
		-0.5, 0, 0.5,
		0, 0, 0.5,

		-0.5, 0, -0.5,
		-0.5, 0.5, -0.5,
		0, 0.5, -0.5,
		0, 0, -0.5,

	//side
		0.5, 0.5, 0.5,
		0, 0.5, 0.5,
		0, 0, 0.5,
		0.5, 0, 0.5,

		0, 0, -0.5,
		0, 0.5, -0.5,
		0.5, 0.5, -0.5,
		0.5, 0, -0.5,

	//top half
		//0
		-0.5, 0.5, -0.5,
		-0.5, 0.5, 0,
		0.5, 0.5, 0,
		0.5, 0.5, -0.5,

		//2
		-0.5, 0.5, 0,
		-0.5, 0.5, 0.5,
		0.5, 0.5, 0.5,
		0.5, 0.5, 0,

		//1
		-0.5, 0.5, -0.5,
		-0.5, 0.5, 0.5,
		0.0, 0.5, 0.5,
		0.0, 0.5, -0.5,


		//3
		0, 0.5, -0.5,
		0, 0.5, 0.5,
		0.5, 0.5, 0.5,
		0.5, 0.5, -0.5,

	//top half but bottom part
	//0
		-0.5, 0, -0.5,
		-0.5, 0, 0,
		0.5, 0, 0,
		0.5, 0, -0.5,

		//2
		-0.5, 0, 0,
		-0.5, 0, 0.5,
		0.5, 0, 0.5,
		0.5, 0, 0,

		//1
		-0.5, 0, -0.5,
		-0.5, 0, 0.5,
		0.0, 0, 0.5,
		0.0, 0, -0.5,


		//3
		0, 0, -0.5,
		0, 0, 0.5,
		0.5, 0, 0.5,
		0.5, 0, -0.5,

	//frontal middle top piece
		//front
		0.5, 0.5, 0,
		-0.5, 0.5, 0,
		-0.5, 0, 0,
		0.5, 0, 0,

		//back
		-0.5, 0, 0,
		-0.5, 0.5, 0,
		0.5, 0.5, 0,
		0.5, 0, 0,

		//right
		0, 0.5, -0.5,
		0, 0.5, 0.5,
		0, 0, 0.5,
		0, 0, -0.5,

		//left
		0, 0, 0.5,
		0, 0.5, 0.5,
		0, 0.5, -0.5,
		0, 0, -0.5,
#pragma endregion

#pragma region slabs

	//bottom slabs!!!
	//top
	-0.5, 0, -0.5,
	-0.5, 0, 0.5,
	0.5, 0, 0.5,
	0.5, 0, -0.5,

	//half top
	//front
			0.5, 0.5, 0.5,
			-0.5, 0.5, 0.5,
			-0.5, 0.0, 0.5,
			0.5, 0.0, 0.5,

			//back
			-0.5, 0.0, -0.5,
			-0.5, 0.5, -0.5,
			0.5, 0.5, -0.5,
			0.5, 0.0, -0.5,

			//left
			-0.5, 0.0, 0.5,
			-0.5, 0.5, 0.5,
			-0.5, 0.5, -0.5,
			-0.5, 0.0, -0.5,

			//right
			0.5, 0.5, -0.5,
			0.5, 0.5, 0.5,
			0.5, 0.0, 0.5,
			0.5, 0.0, -0.5,

		//bottom moddle part
		0.5, 0.0, 0.5,
		-0.5, 0.0, 0.5,
		-0.5, 0.0, -0.5,
		0.5, 0.0, -0.5,
#pragma endregion


	//walls inner part

		//front
		0.5, 0.5, 0,
		-0.5, 0.5, 0,
		-0.5, -0.5, 0,
		0.5, -0.5, 0,

		//back
		-0.5, -0.5, -0,
		-0.5, 0.5, -0,
		0.5, 0.5, -0,
		0.5, -0.5, -0,

		//left
		-0, -0.5, 0.5,
		-0, 0.5, 0.5,
		-0, 0.5, -0.5,
		-0, -0.5, -0.5,

		//right
		0, 0.5, -0.5,
		0, 0.5, 0.5,
		0, -0.5, 0.5,
		0, -0.5, -0.5,


	//walls bottom half
	//0
	0.5, -0.5, -0.5,
	0.5, -0.5, 0,
	-0.5, -0.5, 0,
	-0.5, -0.5, -0.5,

	//2
	0.5, -0.5, 0,
	0.5, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, 0,

	//1
	0.0, -0.5, -0.5,
	0.0, -0.5, 0.5,
	-0.5, -0.5, 0.5,
	-0.5, -0.5, -0.5,


	//3
	0.5, -0.5, -0.5,
	0.5, -0.5, 0.5,
	0, -0.5, 0.5,
	0, -0.5, -0.5,

	//walls side
		//front left
		0.0, 0.5, 0.5,
		-0.5, 0.5, 0.5,
		-0.5, -0.5, 0.5,
		0.0, -0.5, 0.5,


		//front right
		0.5, 0.5, 0.5,
		0.0, 0.5, 0.5,
		0.0, -0.5, 0.5,
		0.5, -0.5, 0.5,


		//back left
		-0.5, -0.5, -0.5,
		-0.5, 0.5, -0.5,
		0.0, 0.5, -0.5,
		0.0, -0.5, -0.5,
				
		//back right
		0, -0.5, -0.5,
		0, 0.5, -0.5,
		0.5, 0.5, -0.5,
		0.5, -0.5, -0.5,


		//left front
		-0.5, -0.5, 0.0,
		-0.5, 0.5, 0.0,
		-0.5, 0.5, -0.5,
		-0.5, -0.5, -0.5,

		//left back
		-0.5, -0.5, 0.5,
		-0.5, 0.5, 0.5,
		-0.5, 0.5, 0.0,
		-0.5, -0.5, 0.0,

		//right front
		0.5, 0.5, -0.5,
		0.5, 0.5, 0.0,
		0.5, -0.5, 0.0,
		0.5, -0.5, -0.5,

		//right back
		0.5, 0.5, 0.0,
		0.5, 0.5, 0.5,
		0.5, -0.5, 0.5,
		0.5, -0.5, 0.0,


	#pragma region LOD1
		//lod 1

			//front
			1.5, 1.5, 1.5,
			-0.5, 1.5, 1.5,
			-0.5, -0.5, 1.5,
			1.5, -0.5, 1.5,

			//back
			-0.5, -0.5, -0.5,
			-0.5, 1.5, -0.5,
			1.5, 1.5, -0.5,
			1.5, -0.5, -0.5,

			//top
			-0.5, 1.5, -0.5,
			-0.5, 1.5, 1.5,
			1.5, 1.5, 1.5,
			1.5, 1.5, -0.5,

			//bottom
			1.5, -0.5, 1.5,
			-0.5, -0.5, 1.5,
			-0.5, -0.5, -0.5,
			1.5, -0.5, -0.5,

			//left
			-0.5, -0.5, 1.5,
			-0.5, 1.5, 1.5,
			-0.5, 1.5, -0.5,
			-0.5, -0.5, -0.5,

			//right
			1.5, 1.5, -0.5,
			1.5, 1.5, 1.5,
			1.5, -0.5, 1.5,
			1.5, -0.5, -0.5,

		#pragma endregion



		//top for decals
		-0.5, 0.5, -0.5,
		-0.5, 0.5, 0.5,
		0.5, 0.5, 0.5,
		0.5, 0.5, -0.5,

		//top for decals
		-0.5, 0.5, -0.5,
		-0.5, 0.5, 0.5,
		0.5, 0.5, 0.5,
		0.5, 0.5, -0.5,

		//top for decals
		-0.5, 0.5, -0.5,
		-0.5, 0.5, 0.5,
		0.5, 0.5, 0.5,
		0.5, 0.5, -0.5,

		//top for decals
		-0.5, 0.5, -0.5,
		-0.5, 0.5, 0.5,
		0.5, 0.5, 0.5,
		0.5, 0.5, -0.5,

};

float vertexUV[] = {
	//front
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//back
	0, 0,
	0, 1,
	1, 1,
	1, 0,

	//top
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//bottom
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//left
	1, 0,
	1, 1,
	0, 1,
	0, 0,

	//right
	1, 1,
	0, 1,
	0, 0,
	1, 0,

#pragma region other

	//grass
	//front
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	0, 0,
	0, 1,
	1, 1,
	1, 0,

	1, 1,
	0, 1,
	0, 0,
	1, 0,

	1, 0,
	0, 0,
	0, 1,
	1, 1,


	//leaves////////////////////////
	//front
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//back
	0, 0,
	0, 1,
	1, 1,
	1, 0,

	//top
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//bottom
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//left
	1, 0,
	1, 1,
	0, 1,
	0, 0,

	//right
	1, 1,
	0, 1,
	0, 0,
	1, 0,


	//torches ///////
	//front
	0.5625, 0.625,
	0.4375, 0.625,
	0.4375, 0,
	0.5625, 0,

	//back
	0.4375, 0,
	0.4375, 0.625,
	0.5625, 0.625,
	0.5625, 0,

	//top
	0.5625, 0.625,
	0.4375, 0.625,
	0.4375, 0.5,
	0.5625, 0.5,

	//bottom
	0.5625, 0.125,
	0.4375, 0.125,
	0.4375, 0,
	0.5625, 0,

	//left
	0.5625, 0,
	0.5625, 0.625,
	0.4375, 0.625,
	0.4375, 0,

	//right
	0.5625, 0.625,
	0.4375, 0.625,
	0.4375, 0,
	0.5625, 0,

	//water
	//front
	1, 0.875,
	0, 0.875,
	0, 0,
	1, 0,

	//back
	0, 0,
	0, 0.875,
	1, 0.875,
	1, 0,

	//top
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//bottom
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//left
	1, 0,
	1, 0.875,
	0, 0.875,
	0, 0,

	//right
	1, 0.875,
	0, 0.875,
	0, 0,
	1, 0,


	//water taller down,
	//front
	1, 0.875,
	0, 0.875,
	0, 0,
	1, 0,

	//back
	0, 0,
	0, 0.875,
	1, 0.875,
	1, 0,
	//left
	1, 0,
	1, 0.875,
	0, 0.875,
	0, 0,

	//right
	1, 0.875,
	0, 0.875,
	0, 0,
	1, 0,


	//
	//front
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//back
	0, 0,
	0, 1,
	1, 1,
	1, 0,

	//left
	1, 0,
	1, 1,
	0, 1,
	0, 0,

	//right
	1, 1,
	0, 1,
	0, 0,
	1, 0,
#pragma endregion

#pragma region stairs


	//half botom
		//front
		1, 0.5,
		0, 0.5,
		0, 0,
		1, 0,

		//back
		0, 0,
		0, 0.5,
		1, 0.5,
		1, 0,

		//left
		1, 0,
		1, 0.5,
		0, 0.5,
		0, 0,

		//right
		1, 0.5,
		0, 0.5,
		0, 0,
		1, 0,

	//top corner piece
	//front left side
		0.5, 0.5,
		0.5, 1,
		0, 1,
		0, 0.5,

	//front right side
		0.5, 1,
		0, 1,
		0, 0.5,
		0.5, 0.5,

		//top corner piece
	//front left side
	1, 0.5,
	1, 1,
	0.5, 1,
	0.5, 0.5,
	
	//front right side
	1, 1,
	0.5, 1,
	0.5, 0.5,
	1, 0.5,

	//side
	0.5, 1,
	0, 1,
	0, 0.5,
	0.5, 0.5,

	//side
	0, 0.5,
	0, 1,
	0.5, 1,
	0.5, 0.5,

	//side
	1, 1,
	0.5, 1,
	0.5, 0.5,
	1, 0.5,

	//side
	0.5, 0.5,
	0.5, 1,
	1, 1,
	1, 0.5,

	//top half stairt
	1, 1,
	0.5, 1,
	0.5, 0,
	1, 0,

	0.5, 1,
	0, 1,
	0, 0,
	0.5, 0,

	1, 0.5,
	0, 0.5,
	0, 0,
	1, 0,

	1, 1,
	0, 1,
	0, 0.5,
	1, 0.5,


	//top half stairt but bottom part
		1, 1,
		0.5, 1,
		0.5, 0,
		1, 0,

		0.5, 1,
		0, 1,
		0, 0,
		0.5, 0,

		1, 0.5,
		0, 0.5,
		0, 0,
		1, 0,

		1, 1,
		0, 1,
		0, 0.5,
		1, 0.5,

	//frontal middle top piece
		//front
		1, 1,
		0, 1,
		0, 0.5,
		1, 0.5,

		//back
		0, 0.5,
		0, 1,
		1, 1,
		1, 0.5,

		//right
		1, 1,
		0.5, 1,
		0.5, 0.5,
		1, 0.5,

		//left
		0.5, 0.5,
		0.5, 1,
		0, 1,
		0, 0.5,
#pragma endregion


	//bottom slabs!!!
	//top
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	//half top
	//front
		1, 1.0,
		0, 1.0,
		0, 0.5,
		1, 0.5,

		//back
		0, 0.5,
		0, 1.0,
		1, 1.0,
		1, 0.5,

		//left
		1, 0.5,
		1, 1.0,
		0, 1.0,
		0, 0.5,

		//right
		1, 1.0,
		0, 1.0,
		0, 0.5,
		1, 0.5,

	//bottom
	1, 1,
	0, 1,
	0, 0,
	1, 0,

	
	//walls inner part
		//front
		1, 1,
		0, 1,
		0, 0,
		1, 0,

		//back
		0, 0,
		0, 1,
		1, 1,
		1, 0,

		//left
		1, 0,
		1, 1,
		0, 1,
		0, 0,

		//right
		1, 1,
		0, 1,
		0, 0,
		1, 0,

	//bottom half walls

	1, 0,
	0.5, 0,
	0.5, 1,
	1, 1,

	0.5, 0,
	0, 0,
	0, 1,
	0.5, 1,

	1, 0,
	0, 0,
	0, 0.5,
	1, 0.5,

	1, 0.5,
	0, 0.5,
	0, 1,
	1, 1,


	//walls side
	//front left
	0.5, 1,
	0, 1,
	0, 0,
	0.5, 0,

	//front right
	1, 1,
	0.5, 1,
	0.5, 0,
	1, 0,

	//back left
	0, 0,
	0, 1,
	0.5, 1,
	0.5, 0,

	//back right
	0.5, 0,
	0.5, 1,
	1, 1,
	1, 0,

	//left front
	0.5, 0,
	0.5, 1,
	0, 1,
	0, 0,

	//left back
	1, 0,
	1, 1,
	0.5, 1,
	0.5, 0,


	//right front
	0.5, 1,
	0, 1,
	0, 0,
	0.5, 0,


	//right back
	1, 1,
	0.5, 1,
	0.5, 0,
	1, 0,

	#pragma region lods

		//front
		2, 1, //
		0, 1, //
		0, -1,// 
		2, -1,//

		//back
		0, -1,//
		0, 1, //
		2, 1, //
		2, -1,//

		//top
		2, 1, //
		0, 1, //
		0, -1,//
		2, -1,//

		//bottom
		2, 1, //
		0, 1, //
		0, -1,//
		2, -1,//

		//left
		2, -1,//
		2, 1, //
		0, 1, //
		0, -1,//

		//right
		2, 1, //
		0, 1, //
		0, -1,//
		2, -1,//



	#pragma endregion


	//top for decals
	1, 0,
	1, 1,
	0, 1,
	0, 0,

	0, 0,
	1, 0,
	1, 1,
	0, 1,

	0, 1,
	0, 0,
	1, 0,
	1, 1,

	1, 1,
	0, 1,
	0, 0,
	1, 0,

};


void Renderer::recreateBlocksTexturesBuffer(BlocksLoader &blocksLoader)
{
	// The slot table; the WebGPU world turns it into a texture array and a
	// slot -> layer table (milestone 7).
	wgpuWorld::setBlockTextures(blocksLoader.gpuIds, blocksLoader.spannedTextures);
}

void Renderer::renderAllBlocksUiTextures(BlocksLoader &blocksLoader, ModelsManager &modelsManager)
{
	// Each block's icon, drawn by wgpuWorld into a wgpu2d render target: an
	// orthographic camera from (3, 3, 3), the block's geometry range and its
	// textures per face. Not before create: the texture packs load (and call
	// this) before the block geometry exists, and create's caller draws them.
	if (!created) { return; }

	auto view = glm::lookAt(glm::vec3{3, 3, 3}, {0, 0, 0}, {0, 1, 0});
	const int TEXTURE_SIZE = 64;
	blocksLoader.blockUiTextures.resize(BlocksCount);

	auto cameraFor = [&](float distFromCamera, float yOffset)
	{
		return glm::ortho(-distFromCamera, distFromCamera, -distFromCamera + yOffset, distFromCamera + yOffset, 0.1f, 10.f) * view;
	};
	// setDistance's camera, for furniture.
	auto cameraForSize = [&](glm::vec3 size)
	{
		float s = std::max(size.x, std::max(size.y, size.z));
		s = glm::clamp(s, 0.4f, 2.f);
		return cameraFor(s - 0.1f * s, -0.1f);
	};

	std::vector<wgpuWorld::BlockIcon> icons;
	for (BlockType i = 1; i < BlocksCount; i++)
	{
		wgpuWorld::BlockIcon icon;
		bool furniture = false;
		if (isBlockMesh(i))
		{
			icon.firstVertex = 0;
			icon.vertexCount = 36;
			icon.viewProjection = cameraFor(0.78f, 0.f);
		}
		else
		{
			int index = -1;
			if (isStairsMesh(i)) { index = ModelsManager::stairsModel; }
			else if (isSlabMesh(i)) { index = ModelsManager::slabModel; }
			else if (isWallMesh(i)) { index = ModelsManager::wallModel; }
			else if (isDecorativeFurniture(i) || isFenceMesh(i)) { index = getDefaultBlockShapeForFurniture(i); furniture = true; }
			if (index < 0) { continue; }

			icon.oneTexture = true;
			icon.firstVertex = blockGeometryForEntities[index].startIndex / 8;
			icon.vertexCount = blockGeometryForEntities[index].componentCount;
			icon.viewProjection = furniture
				? cameraForSize(modelsManager.blockModels[index].getDimensions())
				: cameraFor(0.78f, 0.f);
		}

		for (int j = 0; j < 6; j++)
		{
			const unsigned slot = (unsigned)getGpuIdIndexForBlock(i, j);
			if (j < 4) { icon.slotsA[j] = slot; } else { icon.slotsB[j - 4] = slot; }
		}

		// Nearest filtering, as GL's icon textures. An icon from an
		// earlier call (a reload) is released first; GL's path leaks it.
		blocksLoader.blockUiTextures[i].cleanup();
		gl2d::FrameBuffer target;
		target.create(TEXTURE_SIZE, TEXTURE_SIZE, true);
		blocksLoader.blockUiTextures[i] = target.texture;
		icon.target = target.texture.id;
		icons.push_back(icon);
	}

	wgpuWorld::renderBlockIcons(icons, TEXTURE_SIZE);
}

void Renderer::create(ModelsManager &modelsManager)
{
	reloadShaders();

	recreateBlockGeometryData(modelsManager);

	// The entity geometry: the cube, then every block model, as position,
	// normal and uv per vertex.
	std::vector<float> data;
	data.reserve(2000);
	for (int face = 0; face < 6; face++)
	{


		glm::vec3 normal = {};
		glm::vec3 positions[3] = {};

		for (int i = 0; i < 3; i++)
		{	
			positions[i].x = vertexDataOriginal[i * 3 + face * 3 * 6 + 0];
			positions[i].y = vertexDataOriginal[i * 3 + face * 3 * 6 + 1];
			positions[i].z = vertexDataOriginal[i * 3 + face * 3 * 6 + 2];
		}

		glm::vec3 edge1 = positions[1] - positions[0];
		glm::vec3 edge2 = positions[2] - positions[0];
		normal = glm::normalize(glm::cross(edge1, edge2));

		for (int i = 0; i < 6; i++)
		{

			data.push_back(vertexDataOriginal[i * 3 + face * 3 * 6 + 0]);
			data.push_back(vertexDataOriginal[i * 3 + face * 3 * 6 + 1]);
			data.push_back(vertexDataOriginal[i * 3 + face * 3 * 6 + 2]);

			data.push_back(normal.x);
			data.push_back(normal.y);
			data.push_back(normal.z);

			data.push_back(vertexUVOriginal[i * 2 + face * 2 * 6 + 0]);
			data.push_back(vertexUVOriginal[i * 2 + face * 2 * 6 + 1]);

		}
	}


	auto addModelData = [&](BlockModel &blockModel, int index)
	{
		int startPos = data.size();
		int verticesCount = 0;

		for (int i = 0; i < blockModel.vertices.size() / (3 * 4); i++)
		{

			glm::vec3 a = glm::vec3(blockModel.vertices[i * 12 + 0], blockModel.vertices[i * 12 + 1], blockModel.vertices[i * 12 + 2]);
			glm::vec3 b = glm::vec3(blockModel.vertices[i * 12 + 3], blockModel.vertices[i * 12 + 4], blockModel.vertices[i * 12 + 5]);
			glm::vec3 c = glm::vec3(blockModel.vertices[i * 12 + 6], blockModel.vertices[i * 12 + 7], blockModel.vertices[i * 12 + 8]);
			glm::vec3 d = glm::vec3(blockModel.vertices[i * 12 + 9], blockModel.vertices[i * 12 + 10], blockModel.vertices[i * 12 + 11]);

			glm::vec3 edge1 = b - a;
			glm::vec3 edge2 = c - a;
			glm::vec3 normal = glm::normalize(glm::cross(edge1, edge2));
			
			glm::vec2 uvA = glm::vec2(blockModel.uvs[i * 8 + 0], blockModel.uvs[i * 8 + 1]);
			glm::vec2 uvB = glm::vec2(blockModel.uvs[i * 8 + 2], blockModel.uvs[i * 8 + 3]);
			glm::vec2 uvC = glm::vec2(blockModel.uvs[i * 8 + 4], blockModel.uvs[i * 8 + 5]);
			glm::vec2 uvD = glm::vec2(blockModel.uvs[i * 8 + 6], blockModel.uvs[i * 8 + 7]);

			auto addVertex = [&](glm::vec3 v, glm::vec2 uv) 
			{
				data.push_back(v.x);
				data.push_back(v.y);
				data.push_back(v.z);
				data.push_back(normal.x);
				data.push_back(normal.y);
				data.push_back(normal.z);
				data.push_back(uv.x);
				data.push_back(uv.y);
			};

			addVertex(a, uvA);
			addVertex(b, uvB);
			addVertex(c, uvC);

			addVertex(a, uvA);
			addVertex(c, uvC);
			addVertex(d, uvD);

			verticesCount += 6;
		}

		//for (int i = 0; i < blockModel.vertices.size()/3; i++)
		//{
		//	float x = blockModel.vertices[i * 3];
		//	float y = blockModel.vertices[i * 3 + 1];
		//	float z = blockModel.vertices[i * 3 + 2];
		//
		//	float uvX = blockModel.uvs[i * 2];
		//	float uvY = blockModel.uvs[i * 2 + 1];
		//	glm::vec3 normal = {0,1,0}; //todo
		//	//glm::vec3 edge1 = positions[1] - positions[0];
		//	//glm::vec3 edge2 = positions[2] - positions[0];
		//	//normal = glm::normalize(glm::cross(edge1, edge2));
		//
		//	data.push_back(x);
		//	data.push_back(y);
		//	data.push_back(z);
		//
		//	data.push_back(normal.x);
		//	data.push_back(normal.y);
		//	data.push_back(normal.z);
		//
		//	data.push_back(uvX);
		//	data.push_back(uvY);
		//}
		
		blockGeometryForEntities[index].startIndex = startPos;
		blockGeometryForEntities[index].componentCount = verticesCount;
	};

	for (int i = 0; i < ModelsManager::BLOCK_MODELS_COUNT; i++)
	{
		addModelData(modelsManager.blockModels[i], i);
	}

	// The cube (the first 36 vertices) for dropped block items, and all of
	// it for the inventory's block icons.
	wgpuWorld::setBlockCubeGeometry(data);

	// And each block model as a mesh of its own, in the items' vertex format
	// (the same eight floats), for one held in the hand.
	for (int i = 0; i < ModelsManager::BLOCK_MODELS_COUNT; i++)
	{
		if (blockModelMeshes[i]) { wgpuWorld::removeMesh(blockModelMeshes[i]); blockModelMeshes[i] = 0; }
		const BlockGeometryIndex &range = blockGeometryForEntities[i];
		if (range.componentCount <= 0) { continue; }
		blockModelMeshes[i] = wgpuWorld::newMeshId();
		wgpuWorld::setMesh(blockModelMeshes[i], data.data() + range.startIndex,
			(size_t)range.componentCount * 8 * sizeof(float), nullptr, 0, 0);
	}

#pragma endregion

	created = true;
}

// The near bush's cards, largest first (by area), so a card's place is its
// rank: farther out the grass draws only the first ones and the bush keeps
// its biggest cards (chunkFaces.wgsl's bushCardKept, wgpuWorld's
// bushCardsKept). A card is 4 corners (12 floats), 8 UVs and, with the
// rooibos atlas, 8 atlas UVs, kept together. The corners go round the card,
// so its diagonals are 0-2 and 1-3. Sorting twice changes nothing.
static void sortBushCardsLargestFirst(BlockModel &model)
{
	const size_t cards = model.vertices.size() / 12;
	if (cards < 2 || model.uvs.size() != cards * 8) { return; }
	const bool atlas = model.atlasUvs.size() == model.uvs.size();
	auto corner = [&](size_t card, int k)
	{
		const float *v = &model.vertices[card * 12 + k * 3];
		return glm::vec3(v[0], v[1], v[2]);
	};
	std::vector<std::pair<float, size_t>> order(cards);
	for (size_t c = 0; c < cards; c++)
	{
		const glm::vec3 d0 = corner(c, 2) - corner(c, 0), d1 = corner(c, 3) - corner(c, 1);
		order[c] = {0.5f * glm::length(glm::cross(d0, d1)), c};
	}
	// Stable, ties keep the model's order: the same ranks on every load.
	std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });

	std::vector<float> vertices(model.vertices.size()), uvs(model.uvs.size()), atlasUvs(model.atlasUvs.size());
	for (size_t to = 0; to < cards; to++)
	{
		const size_t from = order[to].second;
		std::copy_n(&model.vertices[from * 12], 12, &vertices[to * 12]);
		std::copy_n(&model.uvs[from * 8], 8, &uvs[to * 8]);
		if (atlas) { std::copy_n(&model.atlasUvs[from * 8], 8, &atlasUvs[to * 8]); }
	}
	model.vertices = std::move(vertices);
	model.uvs = std::move(uvs);
	if (atlas) { model.atlasUvs = std::move(atlasUvs); }

	// How the cover falls off with the cards dropped, for tuning the budget.
	float total = 0;
	for (const auto &o : order) { total += o.first; }
	float sum = 0;
	std::cout << "Grass bush: " << cards << " cards, share of the area in the largest";
	for (size_t c = 0; c < cards; c++)
	{
		sum += order[c].first;
		const size_t n = c + 1;
		if (n == cards / 8 || n == cards / 4 || n == cards / 2 || n == cards * 3 / 4)
		{
			std::cout << " " << n << ": " << (total > 0 ? sum / total : 0.f);
		}
	}
	std::cout << "\n";
}

void Renderer::recreateBlockGeometryData(ModelsManager &modelsManager)
{
	sortBushCardsLargestFirst(modelsManager.blockModels[ModelsManager::grassBushNearModel]);
	sortBushCardsLargestFirst(modelsManager.blockModels[ModelsManager::grassLowPolyClumpModel]);

	auto noRotation = [&](int i)
	{
		return 
			i == ModelsManager::fence ||
			i == ModelsManager::fenceFront ||
			i == ModelsManager::fenceBack ||
			i == ModelsManager::fenceLeft ||
			i == ModelsManager::fenceRight
			;
	};

	static std::vector<float> newVertexData;
	newVertexData.clear();
	int newVertexDataSize = sizeof(vertexData) / sizeof(vertexData[0]);
	int newVertexUVSize = sizeof(vertexUV) / sizeof(vertexUV[0]);
	for (int i = 0; i < ModelsManager::BLOCK_MODELS_COUNT; i++)
	{

		if (noRotation(i))
		{
			newVertexDataSize += modelsManager.blockModels[i].vertices.size();
			newVertexUVSize += modelsManager.blockModels[i].uvs.size();
		}
		else
		{
			newVertexDataSize += modelsManager.blockModels[i].vertices.size() * 4;
			newVertexUVSize += modelsManager.blockModels[i].uvs.size() * 4;
		}

	}

	newVertexData.resize(newVertexDataSize);

	static std::vector<float> newUVData;
	newUVData.clear();
	newUVData.resize(newVertexUVSize);

	// Same layout as the UV table. Zero everywhere but the grass bushes,
	// whose second UV set addresses the rooibos atlas.
	static std::vector<float> newAtlasData;
	newAtlasData.clear();
	newAtlasData.resize(newVertexUVSize, 0.f);


	memcpy(newVertexData.data(), vertexData, sizeof(vertexData));
	memcpy(newUVData.data(), vertexUV, sizeof(vertexUV));

	int currentVertexIndex = sizeof(vertexData) / 4;
	int currentUvIndex = sizeof(vertexUV) / 4;

	//special rotate rotates the block a few degrees each time instead of 90. for crates
	auto addGeometry = [&](BlockGeometryIndex &b, BlockModel &model, bool specialRotate, bool noRotate)
	{
		b.startIndex = currentVertexIndex / (sizeof(float) * 3);
		b.componentCount = model.vertices.size() / (3 * 4);
		memcpy(newVertexData.data() + currentVertexIndex, model.vertices.data(),
			model.vertices.size() * sizeof(float));

		float rotationAngle = glm::radians(20.0f);
		glm::mat2 rotationMatrix = glm::mat2(
			glm::cos(rotationAngle), -glm::sin(rotationAngle),
			glm::sin(rotationAngle), glm::cos(rotationAngle)
		);

		size_t vSize = model.vertices.size();
		if(!noRotate)
		for (int i = 0; i < vSize / 3; i++)
		{
			glm::vec2 angle = {};
			angle.x = model.vertices[i * 3 + 0];
			float y = model.vertices[i * 3 + 1];
			angle.y = model.vertices[i * 3 + 2];

			if (specialRotate)
			{
				angle = rotationMatrix * angle;
			}
			else
			{
				angle = glm::vec2(angle.y, -angle.x); //rotate 90
			}
			newVertexData[currentVertexIndex + model.vertices.size() + i * 3 + 0] = angle.x;
			newVertexData[currentVertexIndex + model.vertices.size() + i * 3 + 1] = y;
			newVertexData[currentVertexIndex + model.vertices.size() + i * 3 + 2] = angle.y;

			if (specialRotate)
			{
				angle = rotationMatrix * angle;
			}
			else
			{
				angle = glm::vec2(angle.y, -angle.x); //rotate 90
			}
			newVertexData[currentVertexIndex + model.vertices.size()*2 + i * 3 + 0] = angle.x;
			newVertexData[currentVertexIndex + model.vertices.size()*2 + i * 3 + 1] = y;
			newVertexData[currentVertexIndex + model.vertices.size()*2 + i * 3 + 2] = angle.y;

			if (specialRotate)
			{
				angle = rotationMatrix * angle;
			}
			else
			{
				angle = glm::vec2(angle.y, -angle.x); //rotate 90
			}
			newVertexData[currentVertexIndex + model.vertices.size()*3 + i * 3 + 0] = angle.x;
			newVertexData[currentVertexIndex + model.vertices.size()*3 + i * 3 + 1] = y;
			newVertexData[currentVertexIndex + model.vertices.size()*3 + i * 3 + 2] = angle.y;
		}

		if (noRotate)
		{
			currentVertexIndex += model.vertices.size();
		}
		else
		{
			currentVertexIndex += model.vertices.size() * 4;
		}

		memcpy(newUVData.data() + currentUvIndex, model.uvs.data(),
			model.uvs.size() * sizeof(float));
		const bool atlas = model.atlasUvs.size() == model.uvs.size() && !model.uvs.empty();
		if (atlas)
		{
			memcpy(newAtlasData.data() + currentUvIndex, model.atlasUvs.data(),
				model.atlasUvs.size() * sizeof(float));
		}

		if (!noRotate)
		{
			memcpy(newUVData.data() + currentUvIndex + model.uvs.size(), model.uvs.data(),
				model.uvs.size() * sizeof(float));
			memcpy(newUVData.data() + currentUvIndex + model.uvs.size() * 2, model.uvs.data(),
				model.uvs.size() * sizeof(float));
			memcpy(newUVData.data() + currentUvIndex + model.uvs.size() * 3, model.uvs.data(),
				model.uvs.size() * sizeof(float));
			if (atlas)
			{
				memcpy(newAtlasData.data() + currentUvIndex + model.atlasUvs.size(), model.atlasUvs.data(),
					model.atlasUvs.size() * sizeof(float));
				memcpy(newAtlasData.data() + currentUvIndex + model.atlasUvs.size() * 2, model.atlasUvs.data(),
					model.atlasUvs.size() * sizeof(float));
				memcpy(newAtlasData.data() + currentUvIndex + model.atlasUvs.size() * 3, model.atlasUvs.data(),
					model.atlasUvs.size() * sizeof(float));
			}
		}


		if (noRotate)
		{
			currentUvIndex += model.uvs.size();
		}
		else
		{
			currentUvIndex += model.uvs.size() * 4;
		}

	};

	for (int i = 0; i < ModelsManager::BLOCK_MODELS_COUNT; i++)
	{
		addGeometry(blockGeometry[i], modelsManager.blockModels[i], 
			i == ModelsManager::crateModel, noRotation(i));
	}

	// A face's orientation keeps its row in 13 bits: bits 13-15 carry flowing
	// water's level (Chunk::bake, chunkFaces.wgsl). More rows than that and
	// model faces would be read as water and drawn as the wrong row.
	const size_t orientationCount = newVertexData.size() / 12;
	if (orientationCount > 8192)
	{
		std::cerr << "Block geometry: " << orientationCount
			<< " orientations, more than the 8192 a face can address\n";
	}

	wgpuWorld::setBlockGeometry(newVertexData, newUVData, newAtlasData);

	// Tall grass up close draws this instead of the generated blades.
	const BlockGeometryIndex &bush = blockGeometry[ModelsManager::grassBushNearModel];
	wgpuWorld::setGrassBush(bush.startIndex, bush.componentCount);
	// Roadmap M0: the low-poly clump, drawn by the same path when asked.
	const BlockGeometryIndex &clump = blockGeometry[ModelsManager::grassLowPolyClumpModel];
	wgpuWorld::setGrassLowPolyClump(clump.startIndex, clump.componentCount);
	// Roadmap M7: the far tuft's faces, and the cards from the blades drawn
	// in their place.
	{
		const BlockGeometryIndex &far = blockGeometry[ModelsManager::grassBushFarModel];
		const BlockGeometryIndex &cards = blockGeometry[ModelsManager::grassFarCardsModel];
		wgpuWorld::setGrassFarCardModels(far.startIndex, far.componentCount, cards.startIndex, cards.componentCount);
	}
	// Roadmap M6: the flowers, each kind's rows and its height.
	{
		const int first = ModelsManager::flowerDaisyModel;
		const int count = ModelsManager::flowerSeedHeadModel - first + 1;
		int rows[4] = {}, quads[4] = {};
		float heights[4] = {};
		for (int k = 0; k < count && k < 4; k++)
		{
			const BlockGeometryIndex &g = blockGeometry[first + k];
			BlockModel &model = modelsManager.blockModels[first + k];
			rows[k] = g.startIndex;
			quads[k] = g.componentCount;
			heights[k] = model.vertices.empty() ? 0.f : model.maxPos.y - model.minPos.y;
		}
		wgpuWorld::setGrassFlowers(rows, quads, heights, count);
	}
}

void Renderer::reloadShaders()
{
	// Milestone 20: the world's WGSL.
	wgpuWorld::reloadShaders();
}

// Milestone 13: one sun shadow cascade's matrix, as renderShadow's
// renderOneFrustum builds it, kept in double throughout (GL stores a float
// mat4 of world coordinates). OpenGL clip space, world coordinates;
// wgpuWorld makes it camera-relative and 0..1 deep. The corners of the
// camera frustum from GL depth -1 to zEnd, turned so the sun is +z, grown to
// a cube as long as their diagonal (the box keeps its size as the camera
// turns), then an orthographic box 500 blocks deeper toward and away from
// the sun, so blockers outside the view still cast.
//
// One difference from GL: GL starts the running maximum at
// -numeric_limits<double>::min(), the smallest positive double negated
// (about -2e-308, not the most negative), so its box always reaches back to
// 0 on each axis: around the world origin that changes little, but a few
// hundred blocks out it spreads the first cascade's 2048 texels over
// hundreds of blocks. Here the maximum starts at lowest().
// A cascade's box is fixed to the world's grid of its map's texels: its size
// doesn't change as the camera turns (a sphere around the slice of the view,
// whose size depends only on the projection), and its middle moves a whole
// texel at a time. A box that slid with the camera moved every shadow's
// edge across the texels as the player walked, so thin shadows (the grass
// blades') crawled and flickered.
// O15: `casters`, when given, gets the same box for culling the casters: its
// far side (away from the sun) just past the receivers instead of
// depthMargin past them, since nothing farther from the sun than every
// receiver can shade one. The map's own matrix (its depth range, so the
// bias) stays as it was. The margin: the near map's slice ends at GL's
// 0.9985 (about 13.3 blocks with the 0.01 near plane), but lighting.wgsl
// reads it out to 16 (blending into the middle map from 13), and in the
// screen's corners those points are up to about 5 blocks outside its
// sphere.
static constexpr double casterMarginAway = 8;
static glm::dmat4 sunCascadeMatrix(Camera &c, glm::vec3 sunPos, double zEnd, double mapSize, glm::dvec3 pivot,
	glm::dmat4 *casters = nullptr)
{
	const double zStart = -1;
	const double depthMargin = 500; // GL's farPlane

	const glm::dmat4 inverseViewProjection = glm::inverse(c.getViewProjectionWithPositionMatrixDouble());
	const glm::dquat lightRotation = glm::conjugate(glm::dquat(glm::rotation(glm::vec3(0, 0, 1), sunPos)));

	glm::dvec3 corners[8];
	glm::dvec3 middle(0.0);
	for (int i = 0; i < 8; i++)
	{
		glm::dvec4 corner = inverseViewProjection * glm::dvec4((i & 1) ? 1 : -1, (i & 2) ? 1 : -1,
			(i & 4) ? zEnd : zStart, 1.0);
		corners[i] = glm::dvec3(corner) / corner.w;
		middle += corners[i] / 8.0;
	}
	double radius = 0;
	for (const glm::dvec3 &corner : corners) { radius = std::max(radius, glm::distance(corner, middle)); }
	// Rounded up to a whole block, so the size holds still.
	radius = std::ceil(radius);

	// The middle, in the light's space about `pivot`, snapped to the map's
	// texels.
	glm::dvec3 center = lightRotation * (middle - pivot);
	const double texel = 2.0 * radius / mapSize;
	center.x = std::floor(center.x / texel) * texel;
	center.y = std::floor(center.y / texel) * texel;
	const glm::dvec3 boxMin = center - radius;
	const glm::dvec3 boxMax = center + radius;

	const glm::dmat4 lightProjection = glm::ortho(boxMin.x, boxMax.x, boxMin.y, boxMax.y,
		-(boxMax.z + depthMargin), -(boxMin.z - depthMargin));
	const glm::dmat4 lightView = glm::mat4_cast(lightRotation) * glm::translate(glm::dmat4(1.0), -pivot);
	if (casters)
	{
		*casters = glm::ortho(boxMin.x, boxMax.x, boxMin.y, boxMax.y,
			-(boxMax.z + depthMargin), -(boxMin.z - casterMarginAway)) * lightView;
	}
	return lightProjection * lightView;
}

// The far cascade: a box around a sphere about the player (not the view's
// slice), so it holds whichever way the camera turns and can be kept from
// frame to frame; snapped to its map's texels as the others are.
static glm::dmat4 sunSphereMatrix(glm::dvec3 middle, double radius, glm::vec3 sunPos, double mapSize, glm::dvec3 pivot,
	glm::dmat4 *casters = nullptr)
{
	const double depthMargin = 500; // GL's farPlane: casters above the box
	const glm::dquat lightRotation = glm::conjugate(glm::dquat(glm::rotation(glm::vec3(0, 0, 1), sunPos)));
	radius = std::ceil(radius);
	glm::dvec3 center = lightRotation * (middle - pivot);
	const double texel = 2.0 * radius / mapSize;
	center.x = std::floor(center.x / texel) * texel;
	center.y = std::floor(center.y / texel) * texel;
	const glm::dvec3 boxMin = center - radius;
	const glm::dvec3 boxMax = center + radius;
	const glm::dmat4 lightProjection = glm::ortho(boxMin.x, boxMax.x, boxMin.y, boxMax.y,
		-(boxMax.z + depthMargin), -(boxMin.z - depthMargin));
	const glm::dmat4 lightView = glm::mat4_cast(lightRotation) * glm::translate(glm::dmat4(1.0), -pivot);
	if (casters)
	{
		*casters = glm::ortho(boxMin.x, boxMax.x, boxMin.y, boxMax.y,
			-(boxMax.z + depthMargin), -(boxMin.z - casterMarginAway)) * lightView;
	}
	return lightProjection * lightView;
}

// Milestone 14: SkyBoxLoaderAndDrawer::drawBefore's choice of two skies and
// their mix, as one weight per sky (day, twilight, night).
static glm::vec3 skyWeightsFor(float timeOfDay)
{
	if (timeOfDay > 1.f) { timeOfDay -= (int)timeOfDay; }
	enum { Day, Twilight, Night };
	const float bias = 2;
	int first = Twilight, second = Day;
	float mix = 0;
	if (timeOfDay <= 0.25f)
	{
		first = Twilight; second = Day;
		mix = std::powf(timeOfDay / 0.25f, 1.f / bias);
	}
	else if (timeOfDay <= 0.50f)
	{
		first = Day; second = Twilight;
		mix = std::powf((timeOfDay - 0.25f) / 0.25f, bias);
	}
	else if (timeOfDay <= 0.75f)
	{
		first = Twilight; second = Night;
		mix = std::powf((timeOfDay - 0.50f) / 0.25f, 1.f / bias);
	}
	else
	{
		first = Night; second = Twilight;
		mix = std::powf((timeOfDay - 0.75f) / 0.25f, bias);
	}
	glm::vec3 weights(0.f);
	weights[first] += 1.f - mix;
	weights[second] += mix;
	return weights;
}

// What the local player holds, as an item or block type (0 for nothing).
// OURCRAFT_HELD_ITEM="name" (as the item's or block's name, e.g. "silver
// sword", "Wood Torch") holds that instead, for scripted screenshots; only
// for the drawing and the held light, not the inventory.
static int heldTypeOf(ClientEntityManager &entityManager, int currentHeldItemIndex)
{
	static const int environmentHeld = []()
	{
		const char *env = std::getenv("OURCRAFT_HELD_ITEM");
		if (!env) { return 0; }
		for (int i = 1; i < lastItem; i++)
		{
			if (i == BlocksCount) { i = ItemsStartPoint; }
			if (Item(i).getItemName() == env) { return i; }
		}
		std::cout << "OURCRAFT_HELD_ITEM: no item named " << env << "\n";
		return 0;
	}();
	if (environmentHeld) { return environmentHeld; }
	auto handItem = entityManager.localPlayer.inventory.getItemFromIndex(currentHeldItemIndex, nullptr);
	return handItem ? handItem->type : 0;
}

// Grass blades: the cells they grow in (chunkFaces.wgsl's vs_blade has the
// packing), from the chunks around the camera. A chunk's cells are worked out
// once and kept until the chunk's faces are uploaded again (its
// geometryVersion: a block broke, was placed or its light changed) or another
// chunk takes its place, a few chunks a frame. `version` changes whenever the
// list does, so the GPU copy is only rewritten then.
namespace
{
	struct GrassChunkCells
	{
		int x = 0, z = 0;          // the chunk's position, to notice a reused Chunk
		unsigned int geometryVersion = 0; // the chunk's, when the cells were worked out
		bool stale = true;
		std::vector<glm::ivec4> cells;
	};

	// The light byte as the faces carry it: sky light high, block light low.
	int grassCellLight(Block &b) { return merge4bits(b.getSkyLight(), b.getLight()); }

	void findGrassCells(Chunk &chunk, std::vector<glm::ivec4> &cells)
	{
		cells.clear();
		// The tall grass's own pictures, as Chunk::bake picks them by the
		// ground: the blades take their colours from the same one, so a tuft
		// is coloured as its sprite is.
		const int plainSprite = getGpuIdIndexForBlock(BlockTypes::grass, 0);
		const int yellowSprite = YELLOW_GRASS_TEXTURE_INDEX * 4;
		const int snowSprite = SNOW_GRASS_TEXTURE_INDEX * 4;
		for (int x = 0; x < CHUNK_SIZE; x++)
			for (int z = 0; z < CHUNK_SIZE; z++)
			{
				const int worldX = x + chunk.data.x * CHUNK_SIZE;
				const int worldZ = z + chunk.data.z * CHUNK_SIZE;
				for (int y = 1; y < CHUNK_HEIGHT - 1; y++)
				{
					Block &b = chunk.unsafeGet(x, y, z);
					const auto type = b.getType();
					if (type == BlockTypes::grassBlock || type == BlockTypes::yellowGrass)
					{
						// A grass top open to the air: short grass grows on
						// it (vs_bush tiles the clump across the block).
						Block &above = chunk.unsafeGet(x, y + 1, z);
						if (above.air())
						{
							const int texture = type == BlockTypes::yellowGrass ? yellowSprite : plainSprite;
							cells.push_back({worldX, y + 1, worldZ, grassCellLight(above) | (texture << 8)});
						}
					}
					else if (type == BlockTypes::grass)
					{
						// A tuft where tall grass grows.
						const auto below = chunk.unsafeGet(x, y - 1, z).getType();
						const int texture = below == BlockTypes::yellowGrass ? yellowSprite
							: below == BlockTypes::snow_dirt ? snowSprite : plainSprite;
						cells.push_back({worldX, y, worldZ, grassCellLight(b) | (texture << 8) | (1 << 19)});
					}
				}
			}
	}

	void collectGrassCells(ChunkSystem &chunkSystem, glm::ivec3 blockPosition, float radius,
		std::vector<glm::ivec4> &cells, uint64_t &version)
	{
		static std::unordered_map<Chunk *, GrassChunkCells> cache;
		static std::vector<Chunk *> window, lastWindow;

		const int reach = (int)std::ceil(radius / CHUNK_SIZE);
		const int centerX = divideChunk(blockPosition.x);
		const int centerZ = divideChunk(blockPosition.z);
		window.clear();
		int budget = 4; // chunks worked out a frame
		bool changed = false;
		for (int dz = -reach; dz <= reach; dz++)
			for (int dx = -reach; dx <= reach; dx++)
			{
				Chunk *chunk = chunkSystem.getChunkSafeFromChunkPos(centerX + dx, centerZ + dz);
				if (!chunk) { continue; }
				window.push_back(chunk);
				GrassChunkCells &entry = cache[chunk];
				if (entry.x != chunk->data.x || entry.z != chunk->data.z
					|| entry.geometryVersion != chunk->geometryVersion) { entry.stale = true; }
				// Not seeing the chunk dirty is no proof it didn't change: it
				// is usually baked again (ChunkSystem::update) before this
				// runs, hence the version. While it waits to be baked the old
				// cells stay, matching the faces still drawn.
				if (chunk->isDirty()) { entry.stale = true; continue; }
				if (entry.stale && budget > 0)
				{
					budget--;
					entry.x = chunk->data.x;
					entry.z = chunk->data.z;
					entry.geometryVersion = chunk->geometryVersion;
					entry.stale = false;
					findGrassCells(*chunk, entry.cells);
					changed = true;
				}
			}
		if (window != lastWindow) { changed = true; lastWindow = window; }

		// Forget the chunks that left the window.
		for (auto it = cache.begin(); it != cache.end();)
		{
			if (std::find(window.begin(), window.end(), it->first) == window.end()) { it = cache.erase(it); }
			else { ++it; }
		}

		if (!changed) { return; }
		version++;
		cells.clear();
		for (Chunk *chunk : window)
		{
			const GrassChunkCells &entry = cache[chunk];
			cells.insert(cells.end(), entry.cells.begin(), entry.cells.end());
		}
	}
}

// Grass blades, each frame: the cells in view out of all those around the
// camera, sorted into wgpuWorld's groups (how far, bare top or tuft). Most
// cells are behind the camera or out of reach, which is what pays for the
// blades of those that are drawn. A cell has as many blades in every band:
// a count that changed with distance showed as grass growing and dying back
// as the player walked. Only the blades' segments differ by band, too far
// out to see.
namespace
{
	// `bareTops`: keep the bare tops with the clumps off too (the shells
	// stand on every cell).
	void grassCellsInView(const std::vector<glm::ivec4> &all, Camera &c, float radius, float density, float clumps,
		bool bareTops, std::vector<glm::ivec4> &cells, wgpuWorld::GrassGroup groups[wgpuWorld::grassGroups])
	{
		// Where each band starts; the last is where the blades give way to
		// the sprites (chunkFaces.wgsl's bladeSpriteShare).
		float bandStart[wgpuWorld::grassBands] = {};
		for (int b = 0; b < wgpuWorld::grassBands; b++) { bandStart[b] = radius * wgpuWorld::grassBandStart[b]; }
		const glm::mat4 projection = c.getProjectionMatrix();
		const glm::mat4 viewProjection = projection * c.getViewMatrix();
		// A cell's blades reach this far from its middle: clip space's
		// margin, sideways and up.
		const float reach = 1.6f;
		const glm::vec2 margin = glm::vec2(std::abs(projection[0][0]), std::abs(projection[1][1])) * reach;

		static std::vector<std::pair<int, glm::ivec4>> seen; // group, cell
		seen.clear();
		int counts[wgpuWorld::grassGroups] = {};
		for (const glm::ivec4 &cell : all)
		{
			const int tuft = (cell.w >> 19) & 1;
			const glm::vec3 relative = glm::vec3(glm::dvec3(cell.x, cell.y - 0.2, cell.z) - c.position);
			const float away = glm::length(glm::vec2(relative.x, relative.z));
			if (away > radius + 0.75f || (!tuft && clumps <= 0.f && !bareTops)) { continue; }
			if (away > 2.5f)
			{
				const glm::vec4 clip = viewProjection * glm::vec4(relative, 1.f);
				if (clip.w < -reach || std::abs(clip.x) > clip.w + margin.x || std::abs(clip.y) > clip.w + margin.y)
				{
					continue;
				}
			}
			int band = 0;
			while (band + 1 < wgpuWorld::grassBands && away >= bandStart[band + 1]) { band++; }
			const int group = band * 2 + tuft;
			counts[group]++;
			seen.push_back({group, glm::ivec4(cell.x, cell.y, cell.z, cell.w | (band << 20))});
		}

		int first[wgpuWorld::grassGroups] = {};
		for (int g = 0, at = 0; g < wgpuWorld::grassGroups; g++)
		{
			first[g] = at;
			at += counts[g];
			const int band = g / 2;
			const int tuft = g & 1;
			const float most = tuft ? wgpuWorld::grassTuftBlades : wgpuWorld::grassClumpBlades * clumps;
			groups[g].firstCell = first[g];
			groups[g].cells = counts[g];
			groups[g].bladesPerCell = (uint32_t)std::ceil(most * density);
			groups[g].segments = tuft ? wgpuWorld::grassTuftSegments[band] : wgpuWorld::grassClumpSegments;
		}
		cells.resize(seen.size());
		for (const auto &entry : seen) { cells[first[entry.first]++] = entry.second; }
	}
}

// How far from the camera the world is drawn whole, in blocks: to the
// nearest chunk not drawn yet (not loaded, or not baked once), across. The
// array's outer ring is left out: it is never drawn, only there for its
// neighbours' baking. Places outside the loaded circle (smaller in the
// weather's fog, ChunkSystem::effectiveSquare) count as not drawn: they
// aren't.
static float horizonFogReady(ChunkSystem &chunkSystem, glm::dvec3 camera)
{
	float nearest = 1e9f;
	const int n = chunkSystem.squareSize;
	if ((int)chunkSystem.loadedChunks.size() < n * n) { return nearest; }
	for (int x = 1; x < n - 1; x++)
		for (int z = 1; z < n - 1; z++)
		{
			Chunk *chunk = chunkSystem.getChunksInMatrixSpaceUnsafe(x, z);
			if (chunk && chunk->geometryVersion > 0 && !chunk->isDontDrawYet()) { continue; }
			const glm::ivec2 at = chunkSystem.fromMatrixSpaceToChunkSpace(x, z);
			// Blocks are centred on whole numbers.
			const double minX = at.x * CHUNK_SIZE - 0.5, minZ = at.y * CHUNK_SIZE - 0.5;
			const double dx = std::max({minX - camera.x, camera.x - (minX + CHUNK_SIZE), 0.0});
			const double dz = std::max({minZ - camera.z, camera.z - (minZ + CHUNK_SIZE), 0.0});
			nearest = std::min(nearest, (float)std::sqrt(dx * dx + dz * dz));
		}
	return nearest;
}

// This frame's waves (renderFromBakedData sets them): their clock and wind.
static float frameWaveTime = 0;
static float frameWaveWind = 0.35f;

// How far the waves lift a dropped item above where the physics has it
// (floating on the still surface): the drawn surface's height there, while
// the surface crosses the item; nothing for one in the air or sunk.
static float floatingLift(ChunkSystem &chunkSystem, glm::dvec3 position, float height)
{
	auto waterAt = [&](int x, int y, int z) -> int
	{
		Block *b = chunkSystem.getBlockSafe(x, y, z);
		if (!b || b->getType() != BlockTypes::water) { return -1; }
		return b->getWaterFalling() ? 0 : (int)b->getWaterLevel();
	};
	double surface = 0;
	if (!waterSurfaceAround(position, height, waterAt, surface)) { return 0.f; }
	const float under = (float)((surface - position.y) / height);
	const float floating = glm::smoothstep(0.f, 0.2f, under) * (1.f - glm::smoothstep(0.8f, 1.f, under));
	if (floating <= 0.f) { return 0.f; }
	return floating * waterWaves::height(position.x, position.z, frameWaveTime, frameWaveWind);
}

void Renderer::renderFromBakedData(ChunkSystem &chunkSystem, Camera &c,
	ProgramData &programData, BlocksLoader &blocksLoader, ClientEntityManager &entityManager, 
	ModelsManager &modelsManager, 
	AdaptiveExposure &adaptiveExposure,
	bool showLightLevels, glm::dvec3 pointPos, bool underWater, int screenX, int screenY,
	float deltaTime, float dayTime, 
	std::uint64_t currentSkinTextureId, bool &playerClicked, float playerRunning,
	BoneTransform &playerHand, int currentHeldItemIndex,
	bool showHand, std::unordered_map<std::uint64_t, PlayerConnectionData> &playersConnectionData
	)
{
	shadingSettings.exposure = adaptiveExposure.currentExposure
		+ getShadingSettings().exposure;

	// The water's waves this frame: their clock and the wind that raises
	// them, the same for the water (lighting.waveTime, lighting.wind) and
	// for what floats on it (floatingLift).
	const float waveTime = waterWaves::time();
	const float waveWind = 0.35f + 0.65f * glm::clamp(weather.rain, 0.f, 1.f);
	frameWaveTime = waveTime;
	frameWaveWind = waveWind;

	if (dayTime > 1.f)
		{ dayTime -= (int)dayTime; }
	glm::vec3 mainLightPosition = sunPos;
	if (dayTime > 0.50)
	{
		mainLightPosition = -sunPos;
	}

	glm::vec3 posFloat = {};
	glm::ivec3 posInt = {};
	glm::ivec3 blockPosition = from3DPointToBlock(c.position);
	c.decomposePosition(posFloat, posInt);

	auto viewMatrix = c.getViewMatrix();
	auto projectionMatrix = c.getProjectionMatrix();
	auto vp = projectionMatrix * viewMatrix;

	float sunTwilight = 0;
	{
		if (dayTime <= 0.25)
		{
			sunTwilight = std::powf(1 - (dayTime / 0.25f), 3.f);
		}
		else if (dayTime <= 0.50)
		{
			sunTwilight = std::powf(((dayTime-0.25f) / 0.25f), 3.f);

		}
		else if (dayTime <= 0.75)
		{
			sunTwilight = 1;
		}
		else if (dayTime <= 1.f)
		{
			sunTwilight = 1;
		}


	}

	auto doDayLightCalculations = [dayTime](auto dayValue, auto nightValue, auto twilightValue)
	{

		auto firstLight = dayValue;
		auto secondLight = dayValue;
		float mix = 0;

		float bias = 2;

		if (dayTime <= 0.25)
		{
			firstLight = twilightValue;
			secondLight = dayValue;
			mix = std::powf(dayTime / 0.25f, 1.f / bias);
		}
		else if (dayTime <= 0.50)
		{
			firstLight = dayValue;
			secondLight = twilightValue;
			mix = std::powf((dayTime - 0.25f) / 0.25f, bias);
		}
		else if (dayTime <= 0.75)
		{
			firstLight = twilightValue;
			secondLight = nightValue;
			mix = std::powf((dayTime - 0.50f) / 0.25f, 1.f / bias);
		}
		else if (dayTime <= 1.f)
		{
			firstLight = nightValue;
			secondLight = twilightValue;
			mix = std::powf((dayTime - 0.75f) / 0.25f, bias);
		}

		return glm::mix(firstLight, secondLight, mix);
		//return (firstLight * (1.f - mix)) + (secondLight * mix);
	};


	//determine sky light intensity.
	int skyLightIntensity = 15;
	{
		float daySkyLight = 15;
		float nightSkyLight = 3;
		float twilightLight = 9;

		// Milestone G1: clouds and rain take sky light levels off.
		skyLightIntensity = std::roundf(doDayLightCalculations(daySkyLight, nightSkyLight, twilightLight)
			- weather.skyLightDrop);
		skyLightIntensity = std::clamp(skyLightIntensity, 0, 15);
		
		//std::cout << skyLightIntensity << "\n";
	}

	// The light's colours through the day (2026-11-26): day by day, the
	// sunset's orange while the sun is up near the horizon, then once it is
	// down a blue hour (dusk) that the orange gives way to fast, then night.
	// Before sunrise the same backwards. Night and dusk are cool but not
	// saturated, as moonlight looks: a saturated blue left green and red
	// things black and turned white ones cyan. Day's values are as before,
	// so noon looks the same. The sky levels and the sky itself keep
	// doDayLightCalculations' mix.
	auto lightThroughDay = [dayTime](glm::vec3 day, glm::vec3 twilight, glm::vec3 dusk, glm::vec3 night)
	{
		if (dayTime <= 0.25f) { return glm::mix(twilight, day, std::powf(dayTime / 0.25f, 0.5f)); }
		if (dayTime <= 0.50f) { return glm::mix(day, twilight, std::powf((dayTime - 0.25f) / 0.25f, 2.f)); }
		// After sunset 0 (the sun just down) .. 1 (the middle of the night),
		// and before sunrise the same, mirrored.
		const float x = dayTime <= 0.75f ? (dayTime - 0.5f) / 0.25f : (1.f - dayTime) / 0.25f;
		constexpr float duskAt = 0.12f; // about a hundredth of the day after sunset
		const glm::vec3 evening = glm::mix(twilight, dusk, glm::smoothstep(0.f, duskAt, x));
		return glm::mix(evening, night, std::powf(glm::clamp((x - duskAt) / (1.f - duskAt), 0.f, 1.f), 0.5f));
	};

	// The night grade's brightness and warmth of the night's light
	// (colorCorrection::nightLightScale), by the night sky's weight.
	glm::vec3 nightLight(1.f);
	float nightSkyBrightness = 1.f; // at full night: the night sky's weight fades it in
	{
		::ShadingSettings cc = getShadingSettings();
		colorCorrection::applyTestOverrides(cc);
		nightLight = colorCorrection::nightLightScale(cc, skyWeightsFor(dayTime).z);
		nightSkyBrightness = glm::dot(colorCorrection::nightLightScale(cc, 1.f),
			glm::vec3(0.2126f, 0.7152f, 0.0722f));
	}

	glm::vec3 sunLightColor = {1,1,1};
	{
		glm::vec3 day(1.5f);
		glm::vec3 twilight = (glm::vec3(255, 159, 107) / 255.f) * 0.3f;
		glm::vec3 dusk = glm::vec3(0.50f, 0.55f, 0.75f) * 0.20f;
		glm::vec3 night = glm::vec3(0.60f, 0.70f, 0.95f) * 0.20f; // the moon

		sunLightColor = lightThroughDay(day, twilight, dusk, night) * weather.sunStrength * nightLight;
	}

	glm::vec3 ambientColor = {1,1,1};
	{
		glm::vec3 day(1.0f);
		glm::vec3 twilight = (glm::vec3(255, 159, 107) / 255.f) * 0.7f;
		glm::vec3 dusk = glm::vec3(0.45f, 0.55f, 0.85f) * 1.0f;
		glm::vec3 night = glm::vec3(0.50f, 0.60f, 0.85f) * 0.55f;

		ambientColor = lightThroughDay(day, twilight, dusk, night) * weather.ambientStrength * nightLight;
	}

	
#pragma region frustum culling and sorting

	//chunk vector copy has only valid non culled chunks!
	std::vector<Chunk*> chunkVectorCopy;
	chunkVectorCopy.reserve(chunkSystem.loadedChunks.size());

	FrustumVolume cameraFrustum(c.getViewProjectionWithPositionMatrixDouble());

	for (auto c : chunkSystem.loadedChunks)
	{
		if (c)
		{
			bool culled = 0;
			c->setCulled(0);

			if (c->isDontDrawYet())
			{
				culled = 1;
			}else
			if (frustumCulling)
			{
				AABBVolume chunkAABB;

				chunkAABB.minVertex = {c->data.x * CHUNK_SIZE, 0, c->data.z * CHUNK_SIZE};
				chunkAABB.maxVertex = {(c->data.x + 1) * CHUNK_SIZE, CHUNK_HEIGHT + 1, (c->data.z + 1) * CHUNK_SIZE};

				if (!CheckFrustumVsAABB(cameraFrustum, chunkAABB))
				{
					c->setCulled(1);
					culled = 1;
				}
			};

			if (!culled)
			{
				chunkVectorCopy.push_back(c);
			}
		}
	}

	//sort chunks
	{
		std::sort(chunkVectorCopy.begin(), chunkVectorCopy.end(),
			[x = divideChunk(blockPosition.x), z = divideChunk(blockPosition.z)](Chunk *b, Chunk *a)
		{
			if (a == nullptr) { return false; }
			if (b == nullptr) { return true; }

			int ax = a->data.x - x;
			int az = a->data.z - z;

			int bx = b->data.x - x;
			int bz = b->data.z - z;

			unsigned long reza = ax * ax + az * az;
			unsigned long rezb = bx * bx + bz * bz;

			return reza < rezb;
		}
		);
	}

#pragma endregion

	// The world: the chunks that survived the frustum culling above, the
	// dropped block items, and how to light them.
	// Dropped block items: a 0.4 cube 0.2 above the item (as GL's block entity
	// shader placed it), its faces' textures, its light.
	static std::vector<wgpuWorld::BlockCube> blockCubes;
	blockCubes.clear();
	for (auto &e : entityManager.droppedItems)
	{
		const auto type = e.second.entityBuffered.type;
		if (!isBlock(type)) { continue; }

		wgpuWorld::BlockCube cube;
		glm::vec3 entityFloat = {};
		glm::ivec3 entityInt = {};
		decomposePosition(e.second.getRubberBandPosition(), entityFloat, entityInt);
		entityFloat += glm::vec3(0, 0.2f + floatingLift(chunkSystem, e.second.getRubberBandPosition(),
			e.second.entityBuffered.getColliderSize().y), 0);

		// The light where it lies, as baked; entities.wgsl lights the cube as
		// a block face is lit, time of day and weather included.
		uint32_t light = 0xF0;
		if (auto b = chunkSystem.getBlockSafe(e.second.getRubberBandPosition() + glm::dvec3(0, 0.2, 0));
			b && !dontUpdateLightSystem)
		{
			light = (uint32_t(b->getSkyLight() & 0xF) << 4) | uint32_t(b->getLight() & 0xF);
		}

		cube.positionInt = glm::ivec4(entityInt, 0);
		cube.positionFloat = glm::vec4(entityFloat, (float)light);
		cube.slotsA = glm::uvec4(getGpuIdIndexForBlock(type, 0), getGpuIdIndexForBlock(type, 1),
			getGpuIdIndexForBlock(type, 2), getGpuIdIndexForBlock(type, 3));
		cube.slotsB = glm::uvec4(getGpuIdIndexForBlock(type, 4), getGpuIdIndexForBlock(type, 5), 0, 0);
		blockCubes.push_back(cube);
	}

	// Milestone G4: the debris of strikes, as small turned cubes: a quarter
	// of the block's texture, or a flat colour (entities.wgsl's Cube flags).
	for (const debris::Piece &piece : debris::pieces())
	{
		const float size = debris::currentSize(piece);
		if (size <= 0.002f) { continue; }

		wgpuWorld::BlockCube cube;
		glm::vec3 pieceFloat = {};
		glm::ivec3 pieceInt = {};
		decomposePosition(piece.position, pieceFloat, pieceInt);

		uint32_t light = 0xF0;
		if (auto b = chunkSystem.getBlockSafe(piece.position); b && !dontUpdateLightSystem)
		{
			light = (uint32_t(b->getSkyLight() & 0xF) << 4) | uint32_t(b->getLight() & 0xF);
		}

		cube.positionInt = glm::ivec4(pieceInt, std::max(1, (int)std::round(size * 1000.f)));
		cube.positionFloat = glm::vec4(pieceFloat, (float)light);
		auto angle = [](float radians)
		{
			const float turns = radians / 6.2831853f;
			return uint32_t((turns - std::floor(turns)) * 65535.f) & 0xFFFFu;
		};
		const uint32_t turn = angle(piece.spin.x) | (angle(piece.spin.y) << 16);
		if (piece.blockType)
		{
			const auto type = piece.blockType;
			cube.slotsA = glm::uvec4(getGpuIdIndexForBlock(type, 0), getGpuIdIndexForBlock(type, 1),
				getGpuIdIndexForBlock(type, 2), getGpuIdIndexForBlock(type, 3));
			cube.slotsB = glm::uvec4(getGpuIdIndexForBlock(type, 4), getGpuIdIndexForBlock(type, 5),
				std::max(turn, 1u), 1u | (uint32_t(piece.quarter & 15u) << 1));
		}
		else
		{
			const glm::uvec3 c = glm::uvec3(glm::clamp(piece.colour, glm::vec3(0.f), glm::vec3(1.f)) * 255.f + 0.5f);
			cube.slotsA = glm::uvec4(c.r | (c.g << 8) | (c.b << 16) | (255u << 24), 0, 0, 0);
			cube.slotsB = glm::uvec4(0, 0, std::max(turn, 1u), 32u);
		}
		blockCubes.push_back(cube);
	}

	wgpuWorld::Lighting lighting;
	lighting.sunDirection = mainLightPosition;
	lighting.sunLightColor = sunLightColor;
	lighting.sunlitLeaves = glm::clamp(getShadingSettings().sunlitLeaves, 0.f, 1.f);
	lighting.ambientColor = ambientColor;
	lighting.skyLightIntensity = skyLightIntensity;
	lighting.baseAmbientExtra = adaptiveExposure.bonusAmbient;
	lighting.exposure = adaptiveExposure.currentExposure;
	lighting.useLights = getShadingSettings().useLights != 0;
	lighting.maxLights = getShadingSettings().maxLights;
	lighting.aoTexture = programData.aoTexture.id;
	// Milestone 13: the sun's shadow cascades, at GL's depths (passed as
	// floats there, so the same rounding here). OURCRAFT_SHADOWS=0|1|2
	// overrides the setting for test runs.
	lighting.shadows = getShadingSettings().shadows;
	if (const char *env = std::getenv("OURCRAFT_SHADOWS")) { lighting.shadows = glm::clamp(std::atoi(env), 0, 2); }
	if (lighting.shadows)
	{
		// The middle cascade reaches middleEnd blocks ahead. It was 44, and
		// past that the far map's 0.7-block texels (view 50) shaded the house
		// and the trees in the user's meadow: their shadows stepped as the
		// sun moved, while the near ones, in the finer maps, held still. At
		// 96 its 2048 texels are about a seventh of a block.
		// OURCRAFT_SHADOW_MIDDLE_END=<blocks> for test runs (44 as before).
		static const double middleEnd = []()
		{
			const char *env = std::getenv("OURCRAFT_SHADOW_MIDDLE_END");
			return env ? std::clamp(std::atof(env), 20.0, 400.0) : 96.0;
		}();
		// GL's depth (-1..1) at middleEnd blocks ahead: where its slice of
		// the view ends.
		const glm::dvec4 endClip = c.getViewProjectionWithPositionMatrixDouble()
			* glm::dvec4(c.position + glm::dvec3(glm::normalize(c.viewDirection)) * middleEnd, 1.0);
		const float cascadeEnds[2] = { 0.9985f, (float)(endClip.z / endClip.w) };
		lighting.shadowMiddleEnd = (float)middleEnd;
		lighting.shadowMiddleBlend = (float)std::max(8.0, middleEnd * 0.15);
		const double mapSizes[3] = { 2048, 2048, 1024 }; // wgpuWorld's shadowMapSizes

		// Each map's grid of texels faces the sun, so as the sun moves the
		// grid turns, about the point the maps' light space is built around.
		// That was the world's origin: turning about a point a hundred blocks
		// off slid the grid near the player across the world, and every
		// thin shadow (a swaying blade's, a leaf's, a fence's) landed on
		// other texels. Followed every frame, they crawled; held and moved on
		// in steps (as tried 2026-11-23), every one near the player reshuffled
		// at once each step, a jitter of the whole meadow's shading about
		// once a second. Now the light space turns about `shadowPivot`, a
		// point near the player moved only once they are 24 blocks from it,
		// so near the player the grid moves about as little as the shadows
		// themselves do, and the near and middle maps follow the sun every
		// frame. OURCRAFT_SHADOW_PIVOT=0 for the world's origin (as before).
		static const bool pivotNearPlayer = []()
		{
			const char *env = std::getenv("OURCRAFT_SHADOW_PIVOT");
			return !env || std::atoi(env) != 0;
		}();
		static glm::dvec3 shadowPivot(0.0);
		static bool shadowPivotSet = false;
		if (pivotNearPlayer)
		{
			const glm::dvec3 off = glm::abs(c.position - shadowPivot);
			if (!shadowPivotSet || std::max({off.x, off.y, off.z}) > 24.0)
			{
				shadowPivot = glm::round(c.position / 16.0) * 16.0;
				shadowPivotSet = true;
			}
		}
		const glm::vec3 sunNow = glm::normalize(mainLightPosition);

		// The far map's sun: held still, and moved on to the real sun in steps
		// of shadowSunStep degrees (about 0.8 s of a 20-minute day), since
		// the far map is kept between frames and drawn again at a step
		// (wgpuWorld fades from the map before to the new one).
		// OURCRAFT_SHADOW_SUN_STEP=<degrees> for test runs (0: drawn again
		// once the sun has moved 0.2 degrees, as before).
		static const float shadowSunStep = []()
		{
			const char *env = std::getenv("OURCRAFT_SHADOW_SUN_STEP");
			return env ? std::max((float)std::atof(env), 0.f) : 0.25f;
		}();
		static glm::vec3 shadowSun(0.f);
		if (shadowSunStep <= 0.f || glm::dot(shadowSun, shadowSun) == 0.f
			|| glm::dot(sunNow, shadowSun) < std::cos(glm::radians(shadowSunStep)))
		{
			shadowSun = sunNow;
		}

		for (int i = 0; i < 2; i++)
		{
			lighting.shadowCascades[i] = sunCascadeMatrix(c, sunNow, cascadeEnds[i], mapSizes[i], shadowPivot,
				&lighting.shadowCasterBoxes[i]);
		}

		// The far cascade, around the player out to where its shadows go
		// (lighting.wgsl's farShadowFade: halfway into the horizon fog) and
		// a margin, and kept: drawn again only once the player has moved a
		// few blocks or the sun a little, and every second or so for the
		// chunks that came and changed. Its shadows are far off, at about a
		// block a texel, and hardly change from frame to frame; it was the
		// most faces of any pass.
		{
			const double fogEnd = (chunkSystem.squareSize / 2.0) * CHUNK_SIZE - CHUNK_SIZE;
			const double fogStart = fogEnd * glm::mix(0.92, 0.15, (double)glm::clamp(getShadingSettings().horizonFog, 0.f, 1.f));
			const double radius = 0.5 * (fogEnd + fogStart) + 48.0;
			static glm::dmat4 matrix(1.0);
			static glm::dmat4 casterBox(1.0);
			static glm::dvec3 drawnAt(0.0);
			static glm::vec3 drawnSun(0.f);
			static double drawnRadius = -1;
			static int age = 0;
			const bool redraw = drawnRadius != radius || age >= 60
				|| glm::distance(c.position, drawnAt) > 8.0
				|| (shadowSunStep > 0.f ? shadowSun != drawnSun
					: glm::dot(shadowSun, drawnSun) < std::cos(glm::radians(0.2f)));
			if (redraw)
			{
				matrix = sunSphereMatrix(c.position, radius, shadowSun, mapSizes[2], shadowPivot, &casterBox);
				drawnAt = c.position;
				drawnSun = shadowSun;
				drawnRadius = radius;
				age = 0;
			}
			else { age++; }
			lighting.shadowCascades[2] = matrix;
			lighting.shadowCasterBoxes[2] = casterBox;
			lighting.farShadowRedraw = redraw;
		}
	}
	// Milestone 14: the sky, the sun and moon, and the fog, from what
	// drawBefore, renderSun and the fog uniforms use.
	lighting.skyWeights = skyWeightsFor(dayTime);
	// The night grade's night brightness on the night sky too (the moon
	// itself stays).
	lighting.nightSkyBrightness = nightSkyBrightness;
	lighting.daySkyColor = programData.skyBoxLoaderAndDrawer.skyConfig.a1;
	lighting.daySkyHorizon = programData.skyBoxLoaderAndDrawer.skyConfig.a2;
	lighting.daySkyG = programData.skyBoxLoaderAndDrawer.skyConfig.g;
	lighting.sunPosition = sunPos;
	lighting.sunTwilight = sunTwilight;
	lighting.sunTexture = programData.skyBoxLoaderAndDrawer.sunTexture.id;
	lighting.moonTexture = programData.skyBoxLoaderAndDrawer.moonTexture.id;
	lighting.fogDistance = (chunkSystem.squareSize / 2.f) * CHUNK_SIZE - CHUNK_SIZE;
	// The horizon fog ends at the nearest chunk not drawn yet: the world
	// goes into the sky before it, so a hole where a chunk is still to come
	// shows only more sky. It closes in fast when one is nearer than the
	// fog (a teleport, the world loading, running ahead of the loading),
	// and draws back slowly as the chunks come in, to the view distance.
	{
		static float reach = -1.f;
		const float target = std::min(horizonFogReady(chunkSystem, c.position), lighting.fogDistance);
		if (reach < 0.f) { reach = target; }
		else if (target < reach) { reach = std::max(target, reach - 160.f * deltaTime); }
		else { reach = std::min(target, reach + 20.f * deltaTime); }
		lighting.fogReach = std::max(reach, 24.f);
		// OURCRAFT_HORIZON_FOG=0..1 holds the Horizon fog setting for test runs.
		static const float horizonFogFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_HORIZON_FOG");
			return env ? (float)std::atof(env) : -1.f;
		}();
		const float horizonFog = horizonFogFromEnvironment >= 0.f ? horizonFogFromEnvironment : getShadingSettings().horizonFog;
		lighting.horizonFogStart = glm::mix(0.92f, 0.15f, glm::clamp(horizonFog, 0.f, 1.f));
	}
	lighting.fogGradient = getShadingSettings().fogGradient;
	lighting.underWater = underWater;
	// Milestone G1: the weather's grey sky (which also hides the sun and the
	// moon) and the rain's thicker near fog.
	// The held light: a block that gives light, held, lights around the
	// player as a torch block does around itself (a level under its own 15,
	// as the air next to one is).
	{
		const int held = heldTypeOf(entityManager, currentHeldItemIndex);
		lighting.heldLight = held > 0 && held < BlocksCount && isLightEmitor((BlockType)held) ? 14 : 0;
	}
	lighting.overcast = weather.overcast;
	lighting.skyDarken = weather.skyDarken;
	lighting.rain = weather.rain;
	// The weather's fog (snow's whiteout, rain's and a storm's grey). Its
	// colour is about what snow in the open looks like in this light
	// (computeAmbient's sky term on a face under the open sky, a little of
	// the sun), a touch blue, and darker in rain and storms; the sky goes to
	// it too, so the world closes into one colour.
	lighting.snow = weather.snow;
	lighting.weatherFog = weather.fog;
	lighting.weatherFogEnd = weather.fogEnd;
	{
		auto toLinear = [](float c) { return c < 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
		const float sky = 0.62f * std::min(toLinear(skyLightIntensity / 15.f * 0.8f + 0.2f), 1.f);
		lighting.weatherFogColour = (ambientColor * sky + sunLightColor * 0.15f) * glm::vec3(0.86f, 0.89f, 0.94f)
			* weather.fogShade;
	}
	// The PSX look: always, or while it snows. OURCRAFT_PSX=0|1|2 overrides
	// the setting, for scripted screenshots.
	{
		static const int environmentPsx = []()
		{
			const char *env = std::getenv("OURCRAFT_PSX");
			return env ? std::atoi(env) : -1;
		}();
		const int psxLook = environmentPsx >= 0 ? environmentPsx : getShadingSettings().psxLook;
		lighting.psx = psxLook == 2 || (psxLook == 1 && weather.snow >= 0.5f);
	}
	// Optimization roadmap O2: merged faces, unless the setting is off or
	// the PSX look is on (its textures and corners would wobble across a
	// whole merged face, not per block). A change rebakes what is loaded.
	{
		const bool greedy = greedyMeshingSettingInEffect() && !lighting.psx;
		if (greedy != greedyMeshingActive())
		{
			setGreedyMeshingActive(greedy);
			for (Chunk *c : chunkSystem.loadedChunks) { if (c) { c->setDirty(true); } }
		}
	}
	// Roadmap F2: the render scale. OURCRAFT_RENDER_SCALE=<share> overrides
	// the setting, for test runs.
	{
		static const float environmentScale = []()
		{
			const char *env = std::getenv("OURCRAFT_RENDER_SCALE");
			return env ? (float)std::atof(env) : -1.f;
		}();
		lighting.renderScale = environmentScale > 0.f ? environmentScale : renderScaleShare();
	}
	// How far indoors the camera is, from the sky light where it stands:
	// 15 is under the open sky (it comes down undimmed through air, leaves
	// and glass), and it drops a level a block sideways from there, so in
	// a room it is 12 or less a few blocks past the door. Eased, so walking
	// through a door doesn't pop.
	{
		static float indoors = 0;
		float target = 0;
		if (auto b = chunkSystem.getBlockSafe(blockPosition.x, blockPosition.y, blockPosition.z))
		{
			target = std::clamp((15 - b->getSkyLight()) / 3.f, 0.f, 1.f);
		}
		const float step = std::min(deltaTime * 2.5f, 1.f);
		indoors += (target - indoors) * step;
		lighting.indoors = indoors;
		// OURCRAFT_INDOORS=<0..1> holds it, for test runs that need the
		// indoor look (the PSX look's finer grid) without a room to stand in.
		static const float environmentIndoors = []()
		{
			const char *env = std::getenv("OURCRAFT_INDOORS");
			return env ? std::clamp((float)std::atof(env), 0.f, 1.f) : -1.f;
		}();
		if (environmentIndoors >= 0.f) { lighting.indoors = environmentIndoors; }
	}
	// The rain on the ground: it gets wetter while rain (not snow, and not
	// in the desert) falls where the camera is, and dries after. The first
	// frame starts as wet as the weather would have made it.
	{
		float rainHere = 0;
		if (Chunk *chunk = chunkSystem.getChunkSafeFromBlockPos(blockPosition.x, blockPosition.z))
		{
			static const bool environmentRain = []()
			{
				const char *env = std::getenv("OURCRAFT_PRECIPITATION");
				return env && std::string(env) == "rain";
			}();
			int kind = precipitationForColumn(chunk->data.biome, blockPosition.y, weather.rain, weather.snow);
			if (precipitationPreview) { kind = precipitationPreview; }
			else if (environmentRain) { kind = precipitationRain; }
			if (kind == precipitationRain) { rainHere = glm::clamp(weather.rain, 0.f, 1.f); }
		}
		static bool started = false;
		if (!started) { started = true; groundWetness = rainHere; }
		constexpr float secondsToSoak = 30.f, secondsToDry = 120.f;
		if (rainHere > 0) { groundWetness += rainHere * deltaTime / secondsToSoak; }
		else { groundWetness -= deltaTime / secondsToDry; }
		static const float environmentWetness = []()
		{
			const char *env = std::getenv("OURCRAFT_WETNESS");
			return env ? (float)std::atof(env) : -1.f;
		}();
		if (environmentWetness >= 0) { groundWetness = environmentWetness; }
		groundWetness = glm::clamp(groundWetness, 0.f, 1.f);
		lighting.wetness = wetGround ? groundWetness : 0.f;
		lighting.rainOnGround = underWater ? 0.f : rainHere;
	}
	// For looking at the lighting (roadmap L0): the panel's choices, or the
	// environment's for scripted screenshots.
	{
		struct Environment { int view = -1, diffuse = -1; float roughness = -1, metallic = -1; };
		static const Environment environment = []()
		{
			Environment e;
			if (const char *env = std::getenv("OURCRAFT_LIGHT_VIEW")) { e.view = std::atoi(env); }
			if (const char *env = std::getenv("OURCRAFT_DIFFUSE")) { e.diffuse = std::atoi(env); }
			if (const char *env = std::getenv("OURCRAFT_ROUGHNESS")) { e.roughness = (float)std::atof(env); }
			if (const char *env = std::getenv("OURCRAFT_METALLIC")) { e.metallic = (float)std::atof(env); }
			return e;
		}();
		static bool started = false;
		if (!started)
		{
			started = true;
			if (environment.view >= 0) { lightView = environment.view; }
			if (environment.diffuse >= 0) { diffuseModel = environment.diffuse; }
			if (environment.roughness >= 0) { overrideRoughness = true; roughnessOverride = environment.roughness; }
			if (environment.metallic >= 0) { overrideMetallic = true; metallicOverride = environment.metallic; }
		}
		lighting.lightView = lightView;
		lighting.diffuseModel = diffuseModel;
		lighting.roughnessOverride = overrideRoughness ? glm::clamp(roughnessOverride, 0.f, 1.f) : -1.f;
		lighting.metallicOverride = overrideMetallic ? glm::clamp(metallicOverride, 0.f, 1.f) : -1.f;
	}
	// Milestone 15: the tone mapper's and FXAA's settings, as GL sets them.
	lighting.tonemapper = getShadingSettings().tonemapper;
	// Milestone G2: the screen effects on top (the weather's overcast holds
	// one, gamePlayLogic the rest).
	lighting.screenEffects = postModifiers::current();
	lighting.saturation = getShadingSettings().toneMapSaturation * lighting.screenEffects.saturation;
	lighting.vibrance = getShadingSettings().toneMapVibrance;
	lighting.gamma = getShadingSettings().toneMapGamma;
	lighting.shadowBoost = getShadingSettings().toneMapShadowBoost;
	lighting.highlightBoost = getShadingSettings().toneMapHighlightBoost;
	lighting.vignette = getShadingSettings().vignette;
	lighting.lift = getShadingSettings().toneMapLift * glm::vec3(0.2f) - glm::vec3(0.1f);
	lighting.gain = getShadingSettings().toneMapGain * glm::vec3(0.4f) + glm::vec3(0.8f);
	lighting.fxaa = getShadingSettings().FXAA;
	// The color correction panel's (rendering/colorCorrection.h), identity
	// when it is off; OURCRAFT_CC over them for scripted shots.
	{
		::ShadingSettings cc = getShadingSettings();
		colorCorrection::applyTestOverrides(cc);
		// The night grade, by the night sky's weight (it fades in after
		// sunset as the sky turns to night); only with grading on.
		if (cc.colorCorrection != 0) { colorCorrection::applyNightGrade(cc, lighting.skyWeights.z); }
		lighting.vibrance = cc.toneMapVibrance;
		lighting.gamma = cc.toneMapGamma;
		lighting.saturation = cc.toneMapSaturation * lighting.screenEffects.saturation;
		lighting.tonemapper = cc.tonemapper;
		lighting.vignette = cc.vignette;
		const bool on = cc.colorCorrection != 0;
		lighting.ccExposure = on ? cc.ccExposure : glm::vec3(1.f);
		lighting.ccBrightness = on ? cc.ccBrightness : glm::vec3(0.f);
		lighting.ccContrast = on ? cc.ccContrast : glm::vec3(1.f);
		lighting.ccMidpoint = cc.ccMidpoint;
		// The look's warmth and tint go on top of the white balance.
		lighting.ccBalance = on ? colorCorrection::whiteBalanceScale(
			glm::clamp(cc.ccTemperature + cc.gradeWarmth, -1.f, 1.f), glm::clamp(cc.ccTint + cc.gradeTint, -1.f, 1.f))
			: glm::vec3(1.f);
		colorCorrection::gradeUniforms(on ? cc : ::ShadingSettings(), lighting);
		lighting.ccFilter = on ? cc.ccFilter * cc.ccFilterIntensity : glm::vec3(1.f);
		lighting.sharpenNear = on ? cc.sharpenNear : 0.f;
		lighting.sharpenFar = on ? cc.sharpenFar : 0.f;
		lighting.sharpenNearDistance = cc.sharpenNearDistance;
		lighting.sharpenFarDistance = cc.sharpenFarDistance;
		lighting.chromaticAberration = on ? cc.chromaticAberration : 0.f;
		lighting.filmGrain = on ? cc.filmGrain : 0.f;
		lighting.grainTone = glm::vec4(cc.grainShadows, cc.grainMidtones, cc.grainHighlights, cc.grainSize);
	}
	// Milestone 16: bloom's uniforms, by the expressions of the bloom
	// filter and apply passes below (GL's run after this frame's exposure
	// update; these use the last frame's luminosity, a frame apart), and the
	// dirt textures (the lens's for bloom, the hit's and water's for G3's
	// splats).
	lighting.bloom = getShadingSettings().bloom && getShadingSettings().bloomMultiplier > 0;
	{
		float threshold = getShadingSettings().bloomTresshold / 100.f;
		threshold *= linearRemap(pow(adaptiveExposure.getLuminosityOrDefaultValueIfDisabeled(), 2.2), 0, 1, 0.8, 1.8);
		float multiplier = getShadingSettings().bloomMultiplier * (2.f / 5.f);
		multiplier *= linearRemap(pow(adaptiveExposure.getLuminosityOrDefaultValueIfDisabeled(), 2.0), 0, 1, 1.2, 0.6);
		lighting.bloomExposure = shadingSettings.exposure;
		lighting.bloomThreshold = underWater ? threshold / 2 : threshold;
		lighting.bloomMultiplier = multiplier / 10000.f;
		// OURCRAFT_SKY_GLOW=0|1 holds the Sky glow on world setting for test runs.
		static const int skyGlowFromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_SKY_GLOW");
			return env ? std::atoi(env) : -1;
		}();
		lighting.skyGlowOnWorld = (skyGlowFromEnvironment >= 0 ? skyGlowFromEnvironment
			: getShadingSettings().skyGlowOnWorld) != 0;
	}
	lighting.lensDirtTexture = programData.lensDirtTexture.id;
	lighting.lensDirtGlare = sunGlare;
	lighting.hitDirtTexture = programData.hitDirtTexture.id;
	lighting.waterDirtTexture = programData.waterDirtTexture.id;
	// Milestone 17: the AO and the reflections.
	lighting.ssao = programData.renderer.ssao;
	lighting.aoViewDistance = (chunkSystem.squareSize / 2.f) * 16.f;
	lighting.ssr = getShadingSettings().SSR != 0;
	// O17: OURCRAFT_SSR=0|1 sets the reflections (the menu's SSR), for timing
	// one against the other. Not saved.
	{
		static const int environmentSsr = []()
		{
			const char *env = std::getenv("OURCRAFT_SSR");
			return env ? std::atoi(env) : -1;
		}();
		if (environmentSsr >= 0) { lighting.ssr = environmentSsr != 0; }
	}
	// O17: the transparent surfaces' reflections at half size (the menu's
	// "Half size" under Screen Space Reflections); OURCRAFT_SSR_HALF=0|1
	// sets it for one run, not saved.
	lighting.ssrHalf = getShadingSettings().halfSizeReflections != 0;
	{
		static const int environmentHalf = []()
		{
			const char *env = std::getenv("OURCRAFT_SSR_HALF");
			return env ? std::atoi(env) : -1;
		}();
		if (environmentHalf >= 0) { lighting.ssrHalf = environmentHalf != 0; }
	}
	// O17: those rays marching a depth pyramid (the menu's "Rays: HI-Z");
	// OURCRAFT_SSR_HIZ=0|1 sets it for one run, not saved.
	lighting.ssrHiz = getShadingSettings().hizReflections != 0;
	{
		static const int environmentHiz = []()
		{
			const char *env = std::getenv("OURCRAFT_SSR_HIZ");
			return env ? std::atoi(env) : -1;
		}();
		if (environmentHiz >= 0) { lighting.ssrHiz = environmentHiz != 0; }
	}
	// Milestone 18: under water.
	lighting.underWaterColor = shadingSettings.underWaterColor;
	lighting.underwaterDarkenStrength = shadingSettings.underwaterDarkenStrength;
	lighting.underwaterDarkenDistance = shadingSettings.underwaterDarkenDistance;
	lighting.fogGradientUnderWater = shadingSettings.fogGradientUnderWater;
	// 18-parity: the animation's clock in wall seconds, what timeGrass is
	// on Windows (std::clock is CPU time elsewhere).
	{
		static const auto animationStart = std::chrono::steady_clock::now();
		lighting.animationTime = std::chrono::duration<float>(std::chrono::steady_clock::now() - animationStart).count();
		// OURCRAFT_FIXED_STEP (glfwMain): the frames' own time instead.
		static const bool fixedStep = std::getenv("OURCRAFT_FIXED_STEP") != nullptr;
		static float frameClock = 0.f;
		frameClock += deltaTime;
		if (fixedStep) { lighting.animationTime = frameClock; }
		if (animationTimeOverride >= 0.f) { lighting.animationTime = animationTimeOverride; }
	}
	lighting.waveTime = waveTime;
	lighting.waterMove = waterTimer;
	// The rings on the water (waterRipples): where the player, the other
	// players, the animals and monsters and the dropped items are, then the
	// rings there are, from the camera.
	{
		waterRipples::beginFrame(deltaTime);
		auto &player = entityManager.localPlayer.entity;
		waterRipples::touch(0, player.position, player.getColliderSize().y, chunkSystem, deltaTime);
		auto track = [&](auto &entities, std::uint64_t kind)
		{
			for (auto &e : entities)
			{
				waterRipples::touch((kind << 56) ^ e.first, e.second.getRubberBandPosition(),
					e.second.entityBuffered.getColliderSize().y, chunkSystem, deltaTime);
			}
		};
		track(entityManager.players, 1);
		track(entityManager.droppedItems, 2);
		track(entityManager.zombies, 3);
		track(entityManager.pigs, 4);
		track(entityManager.cats, 5);
		track(entityManager.goblins, 6);
		waterRipples::endFrame();

		// The snow on the ground (snowCover): how deep it lies, and the
		// same bodies' tracks in it. What has fallen stays white a while
		// after the snowfall.
		snowCover::beginFrame(deltaTime, c.position, chunkSystem, weather.rain, weather.snow);
		snowCover::touch(0, player.position, player.getColliderSize());
		auto trackInSnow = [&](auto &entities, std::uint64_t kind)
		{
			for (auto &e : entities)
			{
				snowCover::touch((kind << 56) ^ e.first, e.second.getRubberBandPosition(),
					e.second.entityBuffered.getColliderSize());
			}
		};
		trackInSnow(entityManager.players, 1);
		trackInSnow(entityManager.droppedItems, 2);
		trackInSnow(entityManager.zombies, 3);
		trackInSnow(entityManager.pigs, 4);
		trackInSnow(entityManager.cats, 5);
		trackInSnow(entityManager.goblins, 6);
		snowCover::endFrame();
		lighting.snow = std::max(lighting.snow, snowCover::lying());

		lighting.rippleCount = 0;
		for (const auto &ring : waterRipples::rings())
		{
			if (lighting.rippleCount >= waterRipples::maxRings) { break; }
			const glm::vec3 relative = glm::vec3(ring.position - c.position);
			lighting.ripples[lighting.rippleCount * 2] = glm::vec4(relative, ring.age);
			lighting.ripples[lighting.rippleCount * 2 + 1] = glm::vec4(ring.strength, ring.life, ring.size,
				ring.splash ? 1.f : 0.f);
			lighting.rippleCount++;
		}
	}
	lighting.dudvTexture = programData.dudv.id;
	lighting.dudvNormalTexture = programData.dudvNormal.id;
	lighting.causticsTexture = programData.causticsTexture.id;
	// Grass blades near the camera (the setting, or OURCRAFT_GRASS=0|1), not
	// under water.
	{
		static const int environmentGrass = []()
		{
			const char *env = std::getenv("OURCRAFT_GRASS");
			return env ? std::atoi(env) : -1;
		}();
		bool blades = environmentGrass >= 0 ? environmentGrass != 0 : getShadingSettings().grassBlades != 0;
		if (grassBladesOverride >= 0) { blades = grassBladesOverride != 0; }
		// Shells (roadmap S0): the panel's, or the environment's for
		// scripted screenshots.
		static bool shellsStarted = false;
		if (!shellsStarted)
		{
			shellsStarted = true;
			if (const char *env = std::getenv("OURCRAFT_SHELLS")) { shells.count = std::atoi(env); }
			if (const char *env = std::getenv("OURCRAFT_SHELL_VIEW")) { shells.view = std::atoi(env); }
			if (const char *env = std::getenv("OURCRAFT_SHELL_SET"))
			{
				// "name=value,name=value", the names ShellSettings's.
				const std::pair<const char *, float *> names[] = {
					{"length", &shells.length}, {"distanceAttenuation", &shells.distanceAttenuation},
					{"density", &shells.density}, {"noiseMin", &shells.noiseMin}, {"noiseMax", &shells.noiseMax},
					{"thickness", &shells.thickness}, {"curvature", &shells.curvature},
					{"displacementStrength", &shells.displacementStrength},
					{"occlusionAttenuation", &shells.occlusionAttenuation}, {"occlusionBias", &shells.occlusionBias},
					{"reach", &shells.reach}, {"red", &shells.color.r}, {"green", &shells.color.g},
					{"blue", &shells.color.b} };
				std::string text = env;
				size_t at = 0;
				while (at < text.size())
				{
					const size_t end = std::min(text.find(',', at), text.size());
					const std::string item = text.substr(at, end - at);
					const size_t equals = item.find('=');
					bool known = false;
					if (equals != std::string::npos)
					{
						for (const auto &name : names)
						{
							if (item.compare(0, equals, name.first) != 0 || std::strlen(name.first) != equals) { continue; }
							*name.second = (float)std::atof(item.c_str() + equals + 1);
							known = true;
						}
					}
					if (!known) { std::cout << "OURCRAFT_SHELL_SET: not a setting: " << item << "\n"; }
					at = end + 1;
				}
			}
			// The blades' density too, 0..1: at 0 the lawn is bare but for
			// the shells.
			if (const char *env = std::getenv("OURCRAFT_GRASS_DENSITY")) { grassDensity = (float)std::atof(env); }
		}
		lighting.shells = shells;
		static std::vector<glm::ivec4> grassCells, grassCellsSeen;
		static uint64_t grassVersion = 0;
		wgpuWorld::GrassGroup grassGroups[wgpuWorld::grassGroups] = {};
		grassCellsSeen.clear();
		{
			// The grass cells' CPU time, beside the GPU passes' (roadmap P4).
			const auto cellsStart = std::chrono::steady_clock::now();
			if (blades)
			{
				collectGrassCells(chunkSystem, blockPosition, grassRadius, grassCells, grassVersion);
				grassCellsInView(grassCells, c, grassRadius, glm::clamp(grassDensity, 0.f, 1.f),
					glm::clamp(grassClumps, 0.f, 1.f), shells.count >= 2, grassCellsSeen, grassGroups);
			}
			wgpuWorld::addCpuTime(wgpuWorld::cpuGrassCells,
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cellsStart).count());
		}
		wgpuWorld::setGrassCells(grassCellsSeen, grassGroups);
		const int detail = grassDetailInEffect();
		wgpuWorld::setGrassBushKeepFar(wgpuWorld::grassDetailKeepFar[detail]);
		// The far cards end at the Grass detail setting's distance, past
		// the near bush's hand-off, and in any case before half-detail
		// chunks, which have no grass: a chunk is half detail when its
		// chunk-grid distance passes lodFullDetailChunks, so its nearest
		// block can be about a chunk and a half nearer than that.
		{
			constexpr float none = 1e9f;
			float gone = wgpuWorld::grassDetailFarCards[detail] > 0.f ? wgpuWorld::grassDetailFarCards[detail] : none;
			if (blades) { gone = std::max(gone, grassRadius * 1.4f); }
			const int fullChunks = lodFullDetailChunks();
			if (fullChunks >= 0) { gone = std::min(gone, std::max((fullChunks - 1.5f) * CHUNK_SIZE, 8.f)); }
			if (gone >= none) { wgpuWorld::setGrassFarCards(0.f, 0.f); }
			else { wgpuWorld::setGrassFarCards(gone * (1.f - wgpuWorld::grassFarFadeShare), gone); }
		}
		lighting.grassRadius = blades ? grassRadius : 0.f;
		lighting.grassDensity = grassDensity;
		lighting.grassClumps = grassClumps;
		lighting.wind = grassWindOverride >= 0.f ? grassWindOverride : waveWind;
	}
	// OURCRAFT_PREPASS=0|1 sets the depth prepass (the panel's zprepass), for
	// timing one against the other.
	static const int environmentPrepass = []()
	{
		const char *env = std::getenv("OURCRAFT_PREPASS");
		return env ? std::atoi(env) : -1;
	}();
	if (environmentPrepass >= 0) { zprepass = environmentPrepass != 0; }
	// O17: OURCRAFT_WATER_PEEL=0|1 sets the water's peel (the menu's water
	// type: what is under the water drawn first and seen through it), for
	// timing one against the other. Not saved.
	static const int environmentWaterPeel = []()
	{
		const char *env = std::getenv("OURCRAFT_WATER_PEEL");
		return env ? std::atoi(env) : -1;
	}();
	const bool waterPeel = environmentWaterPeel >= 0 ? environmentWaterPeel != 0 : getShadingSettings().waterType != 0;
	{
		const auto renderStart = std::chrono::steady_clock::now();
		wgpuWorld::render(c, chunkVectorCopy, blockCubes, shadingSettings.waterColor,
			waterPeel, zprepass, lighting);
		wgpuWorld::addCpuTime(wgpuWorld::cpuWorldRender,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - renderStart).count());
	}

	// GL's u_waterMove: how far the water's textures have scrolled, 0..20.
	waterTimer += deltaTime * 0.09;
	if (waterTimer > 20)
	{
		waterTimer -= 20;
	}

	renderEntities(deltaTime, c, modelsManager, blocksLoader,
		entityManager, vp, c.getProjectionMatrix(), viewMatrix, posFloat, posInt,
		shadingSettings.exposure, chunkSystem, skyLightIntensity,
		currentSkinTextureId, playerClicked, playerRunning, playerHand, currentHeldItemIndex,
		showHand, playersConnectionData);
	// Milestone G1b: the rain and snow around the camera, one sheet per block
	// column, from where the column's highest blocking block stops it. The
	// chunk's biome picks the kind: nothing in the desert, snow in the snow
	// biome and high up (and everywhere else in the snow weather), rain
	// elsewhere. Not under water.
	{
		wgpuWorld::Precipitation precipitation;
		// Rain, or the snow weather's snow (which falls where rain would).
		precipitation.intensity = underWater ? 0.f : std::max(weather.rain, weather.snow);
		if (precipitation.intensity > 0)
		{
			constexpr int radius = 16;
			precipitation.size = radius * 2 + 1;
			precipitation.corner = {blockPosition.x - radius, blockPosition.z - radius};
			precipitation.brightness = std::max(skyLightIntensity / 15.f, 0.08f) * 0.9f;
			precipitation.wind = 0.2f * weather.rain * weather.rain;
			precipitation.columns.assign(precipitation.size * precipitation.size, glm::vec2(0));
			static const bool sheetsFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_PRECIPITATION_STYLE");
				return env && std::string(env) == "sheets";
			}();
			static bool styleChosen = false;
			if (!styleChosen) { styleChosen = true; if (sheetsFromEnvironment) { precipitationParticles = false; } }
			precipitation.particles = precipitationParticles;
			precipitation.density = precipitationDensity;

			static const int environmentPreview = []()
			{
				const char *env = std::getenv("OURCRAFT_PRECIPITATION");
				if (!env) { return 0; }
				if (std::string(env) == "rain") { return 1; }
				if (std::string(env) == "snow") { return 2; }
				return 0;
			}();
			const int preview = precipitationPreview ? precipitationPreview : environmentPreview;

			for (int j = 0; j < precipitation.size; j++)
				for (int i = 0; i < precipitation.size; i++)
				{
					const int x = precipitation.corner.x + i;
					const int z = precipitation.corner.y + j;
					Chunk *chunk = chunkSystem.getChunkSafeFromBlockPos(x, z);
					if (!chunk) { continue; } // not loaded: none

					const int lx = modBlockToChunk(x);
					const int lz = modBlockToChunk(z);
					int top = 0;
					for (int y = CHUNK_HEIGHT - 1; y >= 0; y--)
					{
						if (blockStopsRain(chunk->data.unsafeGet(lx, y, lz).getType())) { top = y + 1; break; }
					}

					float kind = (float)precipitationForColumn(chunk->data.biome, top, weather.rain, weather.snow);
					if (preview) { kind = (float)preview; }
					// A block is centred on its whole number: block y's top
					// face is at y + 0.5, half a block under `top`.
					precipitation.columns[i + j * precipitation.size] = glm::vec2((float)top - 0.5f, kind);
				}
		}
		wgpuWorld::setPrecipitation(precipitation);
	}
	{
		const snowCover::Layer layer = snowCover::layer();
		wgpuWorld::SnowLayer snow;
		snow.draw = layer.any;
		snow.corner = layer.corner;
		snow.columnsAcross = snowCover::columnsAcross;
		snow.columns = layer.columns;
		snow.reach = (float)snowCover::radius;
		snow.trail = layer.trail;
		snow.trailSize = snowCover::trailSize;
		snow.trailBlocks = snowCover::trailBlocks;
		snow.changedRows = layer.changedRows;
		wgpuWorld::setSnow(snow);
	}

	// The world's transparent passes come after the entities.
	wgpuWorld::renderTransparent();

#pragma region automatic exposure
	// The WebGPU world's reading of a frame's average color (it arrives a
	// few frames late), as GL's luminosity. Not while one part of the light
	// is shown alone (lightView): the exposure stays where the whole frame
	// had it, so the part is as bright on the screen as it is in that frame.
	if (lightView == 0)
	{
		glm::vec3 average;
		if (wgpuWorld::takeExposureColor(average))
		{
			glm::vec3 screenColor = glm::pow(average, glm::vec3(1.f / 2.2f));
			averageLuminosity = glm::dot(screenColor, glm::vec3(0.2126, 0.7152, 0.0722));
		}
		adaptiveExposure.update(deltaTime, averageLuminosity);
	}
#pragma endregion

#pragma region lens flare


	{
		auto &renderer2d = programData.ui.renderer2d;
		renderer2d.pushCamera();
		

		//sunPos

		glm::vec2 screenCoords = {};
		glm::vec4 sun3Dpos = glm::vec4(sunPos, 1);
		glm::vec4 sunProjectedCoords = c.getProjectionMatrix() * c.getViewMatrix() * sun3Dpos;

		sunGlare = 0;
		if (sunProjectedCoords.w > 0)
		{
			sunProjectedCoords.x /= sunProjectedCoords.w;
			sunProjectedCoords.y /= sunProjectedCoords.w;
			sunProjectedCoords.x += 1;
			sunProjectedCoords.x /= 2;
			sunProjectedCoords.y += 1;
			sunProjectedCoords.y /= 2;
			sunProjectedCoords.y = 1.f - sunProjectedCoords.y;


			float sunSize = 0;
			float maxSize = 0;
			{
				auto c2 = c;
				c2.viewDirection = glm::vec3(0, 0, -1);

				glm::vec4 sunEdge3Dpos1 = glm::vec4(glm::vec3(0, 0, -4), 1);
				glm::vec4 sunEdge3Dpos2 = glm::vec4(glm::vec3(1, 0, -4), 1);
				glm::vec4 sunEdgeProjectedCoords = c.getProjectionMatrix() * c2.getViewMatrix() * sunEdge3Dpos1;
				glm::vec4 sunEdgeProjectedCoords2 = c.getProjectionMatrix() * c2.getViewMatrix() * sunEdge3Dpos2;
				sunEdgeProjectedCoords.x /= sunEdgeProjectedCoords.w;
				sunEdgeProjectedCoords.x += 1;
				sunEdgeProjectedCoords.x /= 2;

				sunEdgeProjectedCoords2.x /= sunEdgeProjectedCoords2.w;
				sunEdgeProjectedCoords2.x += 1;
				sunEdgeProjectedCoords2.x /= 2;

				sunSize = std::abs(sunEdgeProjectedCoords.x - sunEdgeProjectedCoords2.x) * 1.7;
				maxSize = std::abs(sunEdgeProjectedCoords.x - sunEdgeProjectedCoords2.x);

				//std::cout << queryDataForSunFlare << "\n";
				//std::cout << "MAX: " << int(maxSize * screenX) * int(maxSize * screenX) * 4 << " ";
				maxSize = int(maxSize * screenX) * int(maxSize * screenX) * 4;
			}
			// How many of the sun's pixels the world left visible.
			const int queryDataForSunFlare = wgpuWorld::sunVisibleSamples();
			float sunOcclusionFactor = glm::clamp(queryDataForSunFlare / maxSize, 0.f, 1.f);
			sunOcclusionFactor *= sunOcclusionFactor;

			glm::vec2 center = {0.5,0.5};
			glm::vec2 sunPos = sunProjectedCoords;
			glm::vec2 vectorTwardsCenter = (center - sunPos) * 2.f;

			float globalBrightness = (1 - (glm::length(center - sunPos) / 0.6f)) * sunOcclusionFactor;
			globalBrightness *= 1.f - weather.overcast; // G1: no flare through clouds
			// The lens dirt reaches a little wider than the flare.
			sunGlare = glm::clamp(1.f - glm::length(center - sunPos) / 0.9f, 0.f, 1.f) * sunOcclusionFactor
				* (1.f - weather.overcast);

			if (globalBrightness > 0)
			{

				glm::vec2 flarePos = sunPos;
				for (int i = 0; i < programData.lensFlare.size(); i++)
				{
					float size = sunSize * screenX;
					//float size = 800;
					flarePos += vectorTwardsCenter / (float)programData.lensFlare.size();

					float textureSizeX = programData.lensFlare[i].GetSize().x;
					float textureSizeY = programData.lensFlare[i].GetSize().y;
					float sizeX = size * textureSizeX / programData.maxFlareSize;
					float sizeY = size * textureSizeY / programData.maxFlareSize;

					float distanceToCenter = glm::distance(flarePos, center);
					float alpha = 1.f - (distanceToCenter / glm::length(vectorTwardsCenter));
					alpha = glm::clamp(alpha, 0.3f, 1.f) * 0.70;
					alpha *= globalBrightness;
					
					renderer2d.renderRectangle({
						flarePos.x * screenX - sizeX / 2.f, flarePos.y * screenY - sizeY / 2.f,
						sizeX,sizeY}, programData.lensFlare[i],
						{1.3,1.3,1.3,alpha});

				}

			};



		}
	


		renderer2d.popCamera();
	}


#pragma endregion
}

//draw decal
void Renderer::renderDecal(glm::ivec3 position, Camera &c, Block b, ProgramData &programData,
	float crack)
{
	int decalPosition = 0;
	if (crack <= 0) { return; }
	if (crack > 1) { crack = 1; }
	else
	{
		decalPosition = crack * 10;
		if (decalPosition > 10) { decalPosition = 10; }
	}


	//setup geometry
	static std::vector<int> currentVector;
	currentVector.clear();
	
	if (b.isGrassMesh())
	{
		for (int i = 6; i <= 9; i++)
		{
			currentVector.push_back(mergeShorts(i, getGpuIdIndexForBlock(b.getType(), 0)));

			pushFlagsLightAndPosition(currentVector, position, 0, 0, 15, 15, 0);

		}
	}
	else if (b.getType() == BlockTypes::torch)
	{
		for (int i = 0; i < 6; i++)
		{
			currentVector.push_back(mergeShorts(i + 16, getGpuIdIndexForBlock(b.getType(), i)));

			pushFlagsLightAndPosition(currentVector, position, 0, 0, 15, 15, 0);
		}
	}
	else
	{
		bool isAnimated = b.isAnimatedBlock();

		for (int i = 0; i < 6; i++)
		{
			//todo face type or remove
			currentVector.push_back(mergeShorts(i + isAnimated * 10, getGpuIdIndexForBlock(b.getType(), i)));

			pushFlagsLightAndPosition(currentVector, position, 0, 0,
				15, 15, 0);
		}
	}
	
	wgpuWorld::renderDecal(currentVector, decalPosition, programData.crackTexture.id);
}

void Renderer::renderEntities(
	float deltaTime,
	Camera &c,
	ModelsManager &modelsManager,
	BlocksLoader &blocksLoader, ClientEntityManager &entityManager,
	glm::mat4 &vp, const glm::mat4 &projection,
	glm::mat4 &viewMatrix,
	glm::vec3 posFloat,
	glm::ivec3 posInt,
	float exposure, ChunkSystem &chunkSystem, int 
	skyLightIntensity, std::uint64_t currentSkinTextureId,
	bool &playerClicked, float playerRunning, BoneTransform &playerHand, int currentHeldItemIndex,
	bool showHand, std::unordered_map<std::uint64_t, PlayerConnectionData> &playersConnectionData
	)
{
	struct PerEntityData
	{
		glm::ivec3 entityPositionInt = {};
		glm::vec3 entityPositionFloat = {};
		glm::vec3 color = {1,1,1};
		// The light where it stands, as baked (the shader takes off what the
		// time of day does): sky light << 4 | block light.
		uint32_t light = 0xF0;
		std::uint64_t textureId0;
		std::uint64_t textureId1;
		std::uint64_t textureId2;
		std::uint64_t textureId3;
	};

	static std::vector<glm::mat4> skinningMatrix;
	skinningMatrix.clear();

	static std::vector<PerEntityData> entityData;
	entityData.clear();

	// The entity pass's input: bone matrices, one record per model and one per
	// item, textures as wgpu2d ids (a texture slot is its texture's id, 0 for
	// none).
	static std::vector<glm::mat4> wgpuBones;
	static std::vector<wgpuWorld::ModelInstance> wgpuModels;
	static std::vector<wgpuWorld::ItemInstance> wgpuItems;
	wgpuBones.clear();
	wgpuModels.clear();
	wgpuItems.clear();

	auto textureIdOf = [](std::uint64_t slot) -> uint32_t { return (uint32_t)slot; };

	auto addModel = [&](Model &model, const glm::mat4 *matrices, size_t count, const PerEntityData &data,
		bool firstPerson = false)
	{
		wgpuWorld::ModelInstance instance;
		instance.firstPerson = firstPerson;
		instance.mesh = model.mesh;
		instance.boneBase = (uint32_t)wgpuBones.size();
		wgpuBones.insert(wgpuBones.end(), matrices, matrices + count);
		instance.positionInt = data.entityPositionInt;
		instance.positionFloat = data.entityPositionFloat;
		instance.color = data.color;
		instance.light = data.light;
		instance.textures[0] = textureIdOf(data.textureId0);
		instance.textures[1] = textureIdOf(data.textureId1);
		instance.textures[2] = textureIdOf(data.textureId2);
		instance.textures[3] = textureIdOf(data.textureId3);
		wgpuModels.push_back(instance);
	};

	// The light of the block at `blockPos`, for a model or item in it. Open
	// sky where the chunk is not loaded.
	auto lightAt = [&](glm::ivec3 blockPos) -> uint32_t
	{
		if (dontUpdateLightSystem) { return 0xF0; }
		auto block = chunkSystem.getBlockSafe(blockPos.x, blockPos.y, blockPos.z);
		if (!block) { return 0xF0; }
		return (uint32_t(block->getSkyLight() & 0xF) << 4) | uint32_t(block->getLight() & 0xF);
	};

	glm::mat4 handItemMatrix = glm::mat4{1.f};

	// The held item's type (0 for none or a block), and the held block's (0
	// for none or an item) with how it is drawn in the hand:
	//  - a full block as a small cube, each face its own texture, as a
	//    dropped block is (entities.wgsl's vs_cube; here as six one-face
	//    items, since an item draws with one texture);
	//  - stairs, slabs and walls as their block model, and furniture
	//    (the torch among it) and fences as theirs, with the block's one
	//    texture, as their inventory icons are drawn;
	//  - anything else (grass, flowers and the other cross plants, vines)
	//    as a flat picture of its texture, held as a pixel item is.
	enum class HeldBlockLook { none, cube, model, torch, picture };
	int heldItemType = 0;
	int heldBlock = 0;
	HeldBlockLook heldBlockLook = HeldBlockLook::none;
	int heldBlockModel = 0; // ModelsManager's block model, for model and torch
	if (showHand) // with the UI hidden the held item goes with the hand
	{
		const int held = heldTypeOf(entityManager, currentHeldItemIndex);
		if (held >= ItemsStartPoint) { heldItemType = held; }
		else if (held > 0 && held < BlocksCount)
		{
			heldBlock = held;
			const BlockType block = (BlockType)held;
			if (isBlockMesh(block)) { heldBlockLook = HeldBlockLook::cube; }
			else if (isStairsMesh(block)) { heldBlockLook = HeldBlockLook::model; heldBlockModel = ModelsManager::stairsModel; }
			else if (isSlabMesh(block)) { heldBlockLook = HeldBlockLook::model; heldBlockModel = ModelsManager::slabModel; }
			else if (isWallMesh(block)) { heldBlockLook = HeldBlockLook::model; heldBlockModel = ModelsManager::wallModel; }
			else if (isDecorativeFurniture(block) || isFenceMesh(block))
			{
				heldBlockModel = getDefaultBlockShapeForFurniture(block);
				heldBlockLook = heldBlockModel == ModelsManager::torchModel ? HeldBlockLook::torch : HeldBlockLook::model;
			}
			else { heldBlockLook = HeldBlockLook::picture; }
			// A model that was not loaded draws as the picture.
			if ((heldBlockLook == HeldBlockLook::model || heldBlockLook == HeldBlockLook::torch)
				&& !blockModelMeshes[heldBlockModel])
			{
				heldBlockLook = HeldBlockLook::picture;
			}
		}
	}
	// A held block shown in its own shape (not as a picture), with a pose
	// of its own.
	const bool heldBlockShaped = heldBlockLook == HeldBlockLook::cube
		|| heldBlockLook == HeldBlockLook::model || heldBlockLook == HeldBlockLook::torch;
	// Whatever is held takes the hand's pose, up close: the hand isn't
	// drawn and the item is where the hand would be, through its idle,
	// running and swing poses. Every item drawn as a picture, as the tools
	// and weapons are (theirs run handle bottom left to head top right, as
	// the swords' do), and a block's picture the same way; a block in its
	// shape with poses of its own. The items with a 3D model
	// (assets/models/items/<name>.glb) keep the old way for now, where the
	// hand would hold them. The hand is drawn only with nothing held.
	const bool itemTakesHandPose = [&]()
	{
		if (heldBlock) { return true; }
		if (heldItemType < ItemsStartPoint) { return false; }
		return blocksLoader.itemsGeometry[heldItemType - ItemsStartPoint + 1].model3D.count == 0;
	}();

	auto renderHand = [&]()
	{
		auto &model = modelsManager.rightHand;

		skinningMatrix.clear();
		entityData.clear();

		skinningMatrix.reserve(model.transforms.size());
		entityData.reserve(model.transforms.size());

		{
			BoneTransform handIdle;
			handIdle.position = glm::vec3{0.2,-2.0,-0.5};
			handIdle.rotation = glm::vec3{glm::radians(120.f),0.f,0.f};
			const BoneTransform handRest = handIdle; // before the running bob

			if (playerRunning)
			{
				static Oscilator handOscilator(0.3);
				BoneTransform handIdle2;
				handIdle2.position = glm::vec3{0.1,-2.1,-0.4};
				handIdle2.rotation = glm::vec3{glm::radians(123.f),glm::radians(0.f) ,
				glm::radians(2.f)};

				handOscilator.update(deltaTime);

				if (handOscilator.currentFaze)
				{
					handIdle = handIdle2;
				}
			}

			BoneTransform handHit;
			handHit.position = glm::vec3{0.1,-2.1,-0.9};
			handHit.rotation = glm::vec3{glm::radians(90.f),glm::radians(25.f),glm::radians(5.f)};

			float hitSpeed = 6 * deltaTime;
			float returnSpeed = 1 * deltaTime;

			static bool hitReturn = 0;

			if (playerClicked)
			{
				if (hitReturn)
				{
					if (playerHand.goTowards(handIdle, hitSpeed))
					{
						hitReturn = false;
						playerClicked = false;
					}
				}
				else
				{
					if (playerHand.goTowards(handHit, hitSpeed))
					{
						hitReturn = true;
						playerClicked = false;
					}
				}


			}
			else
			{
				hitReturn = 0;
				playerHand.goTowards(handIdle, returnSpeed);
			}


			auto transform = model.transforms[0]; //loaded from glb file
			auto poseMatrix = playerHand.getPoseMatrix();

			glm::vec3 lookDirection = c.viewDirection;
			glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
			glm::vec3 right = glm::normalize(glm::cross(up, lookDirection));
			up = glm::normalize(glm::cross(lookDirection, right));
			auto rotMatrix = glm::mat4(glm::vec4(right, 0.0f), glm::vec4(up, 0.0f), glm::vec4(-lookDirection, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
			//rotMatrix[0][0] *= -1.0f;

			skinningMatrix.push_back(rotMatrix * glm::scale(glm::vec3{-1,1,1}) * transform * poseMatrix);

			//hand item matrix calculate
			handItemMatrix = skinningMatrix.back() * glm::translate(glm::vec3{0.1,-0.55,-0.4})
				* glm::rotate(glm::radians(180.f), glm::vec3(0, 0, 1))
				* glm::rotate(glm::radians(-45.f), glm::vec3(1, 0, 0))
				* glm::rotate(glm::radians(90.f), glm::vec3(0, 1, 0))
				* glm::scale(glm::vec3(0.45f));
			//handItemMatrix = glm::translate(glm::vec3{0,0,2});

			// An item that takes the hand's pose: two poses of its own, after
			// Minecraft's first-person held item. At rest it is at the
			// screen's right edge, its flat turned sideways so the picture
			// runs into the screen (seen at an angle from the middle, the
			// near pixels big), the tip leaning back and off the edge. At
			// the end of the swing it is in at the bottom middle, tipped
			// forward toward the crosshair, nearly edge on. The swing goes
			// from one to the other and back as the hand's does, with the
			// hand's walking bob on top.
			if (itemTakesHandPose)
			{
				// Each pose: where the grip is on the screen (-1..1 each way,
				// so it keeps its place whatever the window's shape) and how
				// far in front of the camera; then the blade's lean (degrees,
				// toward the left), tip (forward when negative) and twist about
				// itself (-90: the flat toward the screen's middle).
				// The numbers are Minecraft's handheld transform at 70 degrees
				// and 16:9: at rest, and 0.4 of the way through its swing.
				struct ItemPose { glm::vec2 screen; float depth; float lean, tip, twist; };
				ItemPose atRest = {{0.68f, -1.1f}, 0.74f, 0.f, 20.f, -90.f};
				ItemPose swung = {{0.25f, -1.06f}, 0.9f, 44.f, -39.f, -64.f};
				// A block's model (the torch): Minecraft holds its torch by the
				// same transform, and that one stands upright in its picture
				// where a sword lies along the diagonal. So it leans 25 degrees
				// forward where the sword leans 20 back, held a third of the
				// way up, and in the swing it is tipped right over toward the
				// crosshair.
				if (heldBlockLook == HeldBlockLook::torch)
				{
					atRest = {{0.9f, -1.28f}, 0.56f, 0.f, -25.f, -90.f};
					swung = {{0.19f, -0.81f}, 0.88f, 110.f, -70.f, -7.f};
				}
				// A block (a cube, or stairs, a slab, a wall, furniture):
				// Minecraft's held block (its first-person transform at 70
				// degrees and 16:9: the middle at 0.56 right, 0.52 down,
				// 0.72 in, turned 45 degrees), low at the right edge with a
				// corner to the eye. The swing brings it in and down toward
				// the middle, tipped forward, as a block being placed.
				else if (heldBlockShaped)
				{
					atRest = {{0.625f, -1.03f}, 0.72f, 0.f, 0.f, 45.f};
					swung = {{0.3f, -0.95f}, 0.8f, 10.f, -35.f, 30.f};
				}

				// How far through the swing the hand is, 0..1, along the way
				// from its rest to its hit position.
				const glm::vec3 swingWay = handHit.position - handRest.position;
				float swing = glm::dot(playerHand.position - handRest.position, swingWay)
					/ glm::dot(swingWay, swingWay);
				swing = glm::smoothstep(0.f, 1.f, glm::clamp(swing, 0.f, 1.f));

				const float tanHalf = std::tan(c.fovRadians / 2.f);
				auto place = [&](const ItemPose &pose)
				{
					return glm::vec3(pose.screen.x * tanHalf * c.aspectRatio * pose.depth,
						pose.screen.y * tanHalf * pose.depth, -pose.depth);
				};
				auto turn = [](const ItemPose &pose)
				{
					return glm::quat_cast(glm::mat3(glm::rotate(glm::radians(pose.lean), glm::vec3(0, 0, 1))
						* glm::rotate(glm::radians(pose.tip), glm::vec3(1, 0, 0))
						* glm::rotate(glm::radians(pose.twist), glm::vec3(0, 1, 0))));
				};
				const glm::vec3 position = glm::mix(place(atRest), place(swung), swing);
				const glm::quat rotation = glm::slerp(turn(atRest), turn(swung), swing);

				// The pixel item's square is -1..1, but a 16 pixel picture is
				// padded to 28 when loaded (loadFromFileAndAddPadding), so it
				// fills only the middle 16/28 of it: a sword's pommel (a tool's
				// handle end) at the picture's bottom left and its tip at the
				// top right. A 22 pixel picture (the spears, the scythe) has
				// the same size pixels, so it is held at the same point and its
				// longer shaft runs on down. The grip, on the handle, goes to
				// the origin, the blade is turned
				// to point up with its flat toward +z, and the picture is
				// made 0.68 across, Minecraft's size in the hand.
				const float picture = 16.f / 28.f;
				const glm::vec3 grip = {-0.55f * picture, -0.55f * picture, 0.f};
				glm::mat4 bladeUp = glm::rotate(glm::radians(45.f), glm::vec3(0, 0, 1))
					* glm::scale(glm::vec3(0.34f / picture)) * glm::translate(-grip);
				// A block's model is in blocks, centred on its block (the
				// torch stands on y -0.5) and already upright: the grip, 0.2 up
				// from the middle of the block's floor, to the origin, and the
				// block made 0.68 across, as the picture is.
				if (heldBlockLook == HeldBlockLook::torch)
				{
					bladeUp = glm::scale(glm::vec3(0.68f)) * glm::translate(glm::vec3(0.f, 0.3f, 0.f));
				}
				// A block, its middle (a model's, the middle of its bounds:
				// a slab fills only the block's bottom half) to the origin,
				// made 0.4 across, Minecraft's size; furniture bigger than a block is shrunk
				// to fit one.
				else if (heldBlockShaped)
				{
					float size = 1.f;
					glm::vec3 middle = {};
					if (heldBlockLook == HeldBlockLook::model)
					{
						BlockModel &blockModel = modelsManager.blockModels[heldBlockModel];
						const glm::vec3 d = blockModel.getDimensions();
						size = std::max(1.f, std::max(d.x, std::max(d.y, d.z)));
						middle = (blockModel.minPos + blockModel.maxPos) * 0.5f;
					}
					bladeUp = glm::scale(glm::vec3(0.4f / size)) * glm::translate(-middle);
				}

				// The walking bob: the hand's change from its rest while it
				// walks, eased as the hand eases, into the camera's frame.
				static BoneTransform bob = handRest;
				bob.goTowards(handIdle, returnSpeed);
				BoneTransform rest = handRest;
				const glm::mat4 handFrame = glm::scale(glm::vec3{-1,1,1}) * transform;
				const glm::mat4 follow = handFrame * bob.getPoseMatrix() * glm::inverse(rest.getPoseMatrix())
					* glm::inverse(handFrame);

				// The poses are at Minecraft's size, which reaches over a
				// block out: the item draws against the world's depth, so a
				// wall beside the player would cut it off. Shrunk toward the
				// eye it looks the same and stays inside the player's reach.
				const float towardEye = 0.25f;

				// The camera's frame is rotMatrix with its x turned around
				// (rotMatrix's runs left; hence the hand's mirror).
				handItemMatrix = rotMatrix * glm::scale(glm::vec3(towardEye)) * follow * glm::scale(glm::vec3{-1,1,1})
					* glm::translate(position) * glm::mat4_cast(rotation) * bladeUp;
			}

			PerEntityData data = {};
			//data.textureId1 = currentSkinTextureId;
			//data.textureId0 = currentSkinTextureId;
			//data.textureId2 = currentSkinTextureId;
			//data.textureId3 = currentSkinTextureId;

			data.textureId0 = modelsManager.temporaryPlayerHandTextureId;
			data.textureId1 = modelsManager.temporaryPlayerHandTextureId;
			data.textureId2 = modelsManager.temporaryPlayerHandTextureId;
			data.textureId3 = modelsManager.temporaryPlayerHandTextureId;


			glm::dvec3 position = glm::dvec3(posInt) + glm::dvec3(posFloat);

			decomposePosition(position, data.entityPositionFloat, data.entityPositionInt);
			data.light = lightAt(from3DPointToBlock(position));
			entityData.push_back(data);
		}


		// The hand only with nothing held.
		if (showHand && !heldItemType && !heldBlock)
		{
			addModel(model, skinningMatrix.data(), skinningMatrix.size(), entityData.back(), true);
		};

	};

	//render hand draw hand renderHand drawHand
	renderHand();

	std::minstd_rand rng{std::random_device()()};

	auto renderAllEntitiesOfOneType = [&](Model &model, auto &container, bool isPlayers = 0)
	{
		skinningMatrix.clear();
		entityData.clear();

		skinningMatrix.reserve(model.transforms.size() * container.size());
		entityData.reserve(container.size());

		for (auto &e : container)
		{
			PerEntityData data = {};

			glm::mat4 rotMatrix(1.f);

			if constexpr (hasPositionBasedID<decltype(e.second.entityBuffered)>)
			{
				std::uint64_t entityID = e.first;
				auto blockPos = fromEntityIDToBlockPos(entityID);

				Block *b = chunkSystem.getBlockSafe(blockPos.x, blockPos.y, blockPos.z);

				if (b)
				{
					int rotation = b->getRotationFor365RotationTypeBlocks();
					rotMatrix = glm::rotate(glm::radians(90.f * rotation), glm::vec3(0, 1, 0));
				}

			}
			else
			{
				rotMatrix = e.second.getBodyRotationMatrix();
			}


			if constexpr (hasCanBeKilled<decltype(e.second.entityBuffered)>)
			{
				if (e.second.wasKilled)
				{
					data.color = {0.6,0.2,0.2};
					rotMatrix = rotMatrix * glm::rotate(PI / 2.f, glm::vec3{0,0,1});

					if (e.second.wasKilledTimer <= 0)
					{
						continue;
					}
				}
			}

			for (int i = 0; i < model.transforms.size(); i++)
			{
				skinningMatrix.push_back(rotMatrix * model.transforms[i]);
			}

			//todo set kill animation or something

			e.second.setEntityMatrixFull(skinningMatrix.data() +
				(skinningMatrix.size() - model.transforms.size()), model, 
				deltaTime, rng, rotMatrix);

			if (isPlayers)
			{

				auto found = playersConnectionData.find(e.first);

				if (found != playersConnectionData.end())
				{
					//todo armour here!
					data.textureId0 = found->second.skinTextureId;
					data.textureId1 = modelsManager.gpuIds[ModelsManager::HelmetTestTexture];
					data.textureId2 = found->second.skinTextureId;
					data.textureId3 = found->second.skinTextureId;
				}
				else
				{
					data.textureId0 = modelsManager.gpuIds[e.second.getTextureIndex()];
					data.textureId1 = data.textureId0;
					data.textureId2 = data.textureId0;
					data.textureId3 = data.textureId0;
				}

			}
			else
			{
				data.textureId0 = modelsManager.gpuIds[e.second.getTextureIndex()];
				data.textureId1 = data.textureId0;
				data.textureId2 = data.textureId0;
				data.textureId3 = data.textureId0;
			}

			//if constexpr (hasSkinTextureId<decltype(e.second)>)
			//{
			//	if (e.second.skinTextureId)
			//	{
			//		data.textureId = e.second.skinTextureId;
			//	}
			//	else
			//	{
			//		data.textureId = modelsManager.gpuIds[e.second.getTextureIndex()];
			//	}
			//
			//}
			//else
			//{
			//	data.textureId = modelsManager.gpuIds[e.second.getTextureIndex()];
			//}

			glm::ivec3 blockPos = {};

			if constexpr (hasPositionBasedID<decltype(e.second.entityBuffered)>)
			{
				std::uint64_t entityID = e.first;
				blockPos = fromEntityIDToBlockPos(entityID);

				data.entityPositionFloat = {0,-0.5,0};
				data.entityPositionInt = blockPos;
			}
			else
			{
				decomposePosition(e.second.getRubberBandPosition(), data.entityPositionFloat, data.entityPositionInt);
				blockPos = {from3DPointToBlock(e.second.getRubberBandPosition())};
			}

			data.light = lightAt(blockPos);

			entityData.push_back(data);

			addModel(model, skinningMatrix.data() + (skinningMatrix.size() - model.transforms.size()),
				model.transforms.size(), data);
		}
	};

	renderAllEntitiesOfOneType(modelsManager.human, entityManager.players, true);
	renderAllEntitiesOfOneType(modelsManager.human, entityManager.zombies);
	renderAllEntitiesOfOneType(modelsManager.pig, entityManager.pigs);
	renderAllEntitiesOfOneType(modelsManager.cat, entityManager.cats);
	renderAllEntitiesOfOneType(modelsManager.goblin, entityManager.goblins);
	renderAllEntitiesOfOneType(modelsManager.trainingDummy, entityManager.trainingDummy);
	renderAllEntitiesOfOneType(modelsManager.scareCrow, entityManager.scareCrows);

	static gl2d::Texture tempWhite;
	if (!tempWhite.id)
	{
		tempWhite.create1PxSquare();
	}

#pragma region item entities

	{

		//not for blocks
		auto renderOneItem = [&](auto type, glm::dvec3 pos, uint32_t light, glm::mat4 *mat = 0)
		{
			std::uint64_t texture;

			unsigned int mesh = 0;
			bool isA3DModel = 0;

			if (type >= ItemsStartPoint)
			{


				BlocksLoader::FullItemGeometryData geometry = blocksLoader.itemsGeometry[type - ItemsStartPoint + 1];

				//this means this is a model
				if (geometry.model3D.count)
				{
					texture = geometry.model3D.gpuId;
					if (texture == 0)
					{
						texture = tempWhite.id;
					}

					isA3DModel = true;
					mesh = geometry.model3D.mesh;
				}
				else
				{
					texture = blocksLoader.gpuIdsItems
						[type - ItemsStartPoint];

					isA3DModel = false;
					mesh = geometry.model2D.mesh;
				}


			}
			else
			{
				return;
				//texture = blocksLoader.gpuIds
				//	[getGpuIdIndexForBlock(type, 0)];
			}

			{
				// One item: its mesh, texture, placement and brightness.
				wgpuWorld::ItemInstance item;
				item.mesh = mesh;
				item.texture = textureIdOf(texture);
				if (mat)
				{
					decomposePosition(c.position, item.positionFloat, item.positionInt);
					item.model = *mat;
				}
				else
				{
					decomposePosition(pos, item.positionFloat, item.positionInt);
					item.positionFloat += glm::vec3(0, 0.4, 0);
					item.model = glm::scale(glm::vec3{isA3DModel ? 1.f : 0.4f});
				}
				item.light = light;
				item.firstPerson = mat != nullptr; // only the held item comes with a matrix
				wgpuItems.push_back(item);
			}

		
		};

		//todo instance rendering
		for (auto &e : entityManager.droppedItems)
		{
			//continue;
			if (isBlock(e.second.entityBuffered.type)) { continue; }
			if (!e.second.entityBuffered.type) { continue; }

			const glm::dvec3 place = e.second.getRubberBandPosition();
			renderOneItem(e.second.entityBuffered.type,
				place + glm::dvec3(0, floatingLift(chunkSystem, place, e.second.entityBuffered.getColliderSize().y), 0),
				lightAt(from3DPointToBlock(place + glm::dvec3(0, 0.2, 0))));

		}


		//hand item
		if (heldItemType)
		{
			renderOneItem(heldItemType, {}, lightAt(from3DPointToBlock(glm::dvec3(posInt) + glm::dvec3(posFloat))),
				&handItemMatrix);
		}
		// A held block (heldBlockLook says how), drawn as items are: a mesh
		// and one of the block's textures each.
		else if (heldBlock)
		{
			// The meshes made here, once: the cube's six faces (the cube of
			// the dropped blocks, vertexDataOriginal, a face at a time, in
			// getGpuIdIndexForBlock's face order), and the flat picture, a
			// square seen from both sides the size of a pixel item's
			// picture (16 of the 28 pixels of its padded square, -1..1).
			static unsigned int cubeFaceMeshes[6] = {};
			static unsigned int pictureMesh = 0;
			if (!pictureMesh)
			{
				for (int face = 0; face < 6; face++)
				{
					const float *p = vertexDataOriginal + face * 18;
					const float *uv = vertexUVOriginal + face * 12;
					const glm::vec3 a(p[0], p[1], p[2]), b(p[3], p[4], p[5]), cc(p[6], p[7], p[8]);
					const glm::vec3 normal = glm::normalize(glm::cross(b - a, cc - a));
					float vertices[6 * 8];
					for (int i = 0; i < 6; i++)
					{
						float *v = vertices + i * 8;
						v[0] = p[i * 3]; v[1] = p[i * 3 + 1]; v[2] = p[i * 3 + 2];
						v[3] = normal.x; v[4] = normal.y; v[5] = normal.z;
						v[6] = uv[i * 2]; v[7] = uv[i * 2 + 1];
					}
					cubeFaceMeshes[face] = wgpuWorld::newMeshId();
					wgpuWorld::setMesh(cubeFaceMeshes[face], vertices, sizeof(vertices), nullptr, 0, 0);
				}

				const float s = 16.f / 28.f;
				const float picture[] = {
					 s,  s, 0.f,  0, 0, 1,  1, 1,
					-s,  s, 0.f,  0, 0, 1,  0, 1,
					-s, -s, 0.f,  0, 0, 1,  0, 0,
					-s, -s, 0.f,  0, 0, 1,  0, 0,
					 s, -s, 0.f,  0, 0, 1,  1, 0,
					 s,  s, 0.f,  0, 0, 1,  1, 1,

					-s,  s, 0.f,  0, 0, -1,  0, 1,
					 s,  s, 0.f,  0, 0, -1,  1, 1,
					-s, -s, 0.f,  0, 0, -1,  0, 0,
					 s, -s, 0.f,  0, 0, -1,  1, 0,
					-s, -s, 0.f,  0, 0, -1,  0, 0,
					 s,  s, 0.f,  0, 0, -1,  1, 1,
				};
				pictureMesh = wgpuWorld::newMeshId();
				wgpuWorld::setMesh(pictureMesh, picture, sizeof(picture), nullptr, 0, 0);
			}

			wgpuWorld::ItemInstance item;
			decomposePosition(c.position, item.positionFloat, item.positionInt);
			item.model = handItemMatrix;
			item.light = lightAt(from3DPointToBlock(glm::dvec3(posInt) + glm::dvec3(posFloat)));
			// A block that gives light is lit by itself, as where it stands
			// in the world: full block light, or a torch is black at night.
			if (isLightEmitor((BlockType)heldBlock)) { item.light |= 0xF; }
			item.firstPerson = true;
			auto textureOfFace = [&](int face)
			{
				return (uint32_t)blocksLoader.texturesIds[getGpuIdIndexForBlock(heldBlock, face)];
			};

			if (heldBlockLook == HeldBlockLook::cube)
			{
				for (int face = 0; face < 6; face++)
				{
					item.mesh = cubeFaceMeshes[face];
					item.texture = textureOfFace(face);
					wgpuItems.push_back(item);
				}
			}
			else
			{
				item.mesh = heldBlockLook == HeldBlockLook::picture ? pictureMesh : blockModelMeshes[heldBlockModel];
				item.texture = textureOfFace(0);
				wgpuItems.push_back(item);
			}
		}


	}


#pragma endregion

	wgpuWorld::renderEntities(wgpuBones, wgpuModels, wgpuItems);
}

float cubePositions[] = {
		-0.5f, +0.5f, +0.5f, // 0
		+0.5f, +0.5f, +0.5f, // 1
		+0.5f, +0.5f, -0.5f, // 2
		-0.5f, +0.5f, -0.5f, // 3
		-0.5f, +0.5f, -0.5f, // 4
		+0.5f, +0.5f, -0.5f, // 5
		+0.5f, -0.5f, -0.5f, // 6
		-0.5f, -0.5f, -0.5f, // 7
		+0.5f, +0.5f, -0.5f, // 8
		+0.5f, +0.5f, +0.5f, // 9
		+0.5f, -0.5f, +0.5f, // 10
		+0.5f, -0.5f, -0.5f, // 11
		-0.5f, +0.5f, +0.5f, // 12
		-0.5f, +0.5f, -0.5f, // 13
		-0.5f, -0.5f, -0.5f, // 14
		-0.5f, -0.5f, +0.5f, // 15
		+0.5f, +0.5f, +0.5f, // 16
		-0.5f, +0.5f, +0.5f, // 17
		-0.5f, -0.5f, +0.5f, // 18
		+0.5f, -0.5f, +0.5f, // 19
		+0.5f, -0.5f, -0.5f, // 20
		-0.5f, -0.5f, -0.5f, // 21
		-0.5f, -0.5f, +0.5f, // 22
		+0.5f, -0.5f, +0.5f, // 23
};

unsigned int cubeIndicesData[] = {
	0,   1,  2,  0,  2,  3, // Top
	4,   5,  6,  4,  6,  7, // Back
	8,   9, 10,  8, 10, 11, // Right
	12, 13, 14, 12, 14, 15, // Left
	16, 17, 18, 16, 18, 19, // Front
	20, 22, 21, 20, 23, 22, // Bottom
};

void GyzmosRenderer::render(Camera &c, glm::ivec3 posInt, glm::vec3 posFloat)
{
	// WebGPU has no wireframe polygon mode: each cube triangle's three edges
	// become line segments, which is what glPolygonMode(GL_LINE) draws
	// (face diagonals included). Points are camera-relative, integer part
	// first, as the cube shader does.
	{
		static std::vector<glm::vec3> points;
		points.clear();
		for (auto &cube : cubes)
		{
			const glm::vec3 base = glm::vec3(glm::ivec3(cube.x, cube.y, cube.z) - posInt) - posFloat
				+ glm::vec3(cube.posFloatX, cube.posFloatY, cube.posFloatZ);
			const glm::vec3 size = {cube.sizeX, cube.sizeY, cube.sizeZ};
			auto corner = [&](unsigned int index)
			{
				return base + size * glm::vec3(cubePositions[index * 3], cubePositions[index * 3 + 1],
					cubePositions[index * 3 + 2]);
			};
			for (int t = 0; t < 36; t += 3)
			{
				for (int e = 0; e < 3; e++)
				{
					points.push_back(corner(cubeIndicesData[t + e]));
					points.push_back(corner(cubeIndicesData[t + (e + 1) % 3]));
				}
			}
		}
		for (auto &line : lines)
		{
			points.push_back(glm::vec3(glm::dvec3(line.a) - c.position));
			points.push_back(glm::vec3(glm::dvec3(line.b) - c.position));
		}
		wgpuWorld::renderLines(points);
	}

	cubes.clear();
	lines.clear();
}

void AdaptiveExposure::update(float deltaTime, float newLuminosity)
{

	auto moveTowards = [&](float &current, float to, float speed)
	{
		float diff = to - current;

		if (diff < 0)
		{
			current -= deltaTime * speed;

			if (current < to)
			{
				current = to;
			}
		}
		else if (diff > 0)
		{
			current += deltaTime * speed;

			if (current > to)
			{
				current = to;
			}
		}
	};

	moveTowards(currentLuminosity, newLuminosity, 0.3);

	float newValue = linearRemap(currentLuminosity, 0, 1, maxExposure, minExposure);
	moveTowards(currentExposure, newValue, 0.1);


	float newValuebonusAmbient = linearRemap(currentLuminosity, 0, 0.3, 0.35, 0);
	moveTowards(bonusAmbient, newValuebonusAmbient, 0.1);

	//if (currentLuminosity > 0.50)
	//{
	//	currentExposure -= deltaTime * 0.2;
	//}
	//
	//if (currentLuminosity < 0.4)
	//{
	//	currentExposure += deltaTime * 0.2;
	//}

	currentExposure = glm::clamp(currentExposure, minExposure, maxExposure);
	bonusAmbient = glm::clamp(bonusAmbient, 0.f, 0.35f);



}

float AdaptiveExposure::getLuminosityOrDefaultValueIfDisabeled()
{
	return currentLuminosity;
}
