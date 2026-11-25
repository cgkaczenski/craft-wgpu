#pragma once
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <glm/gtx/transform.hpp>


int getViewDirectionRotation(glm::vec3 vec);

struct Camera
{
	Camera() = default;
	Camera(float aspectRatio, float fovRadians)
		:aspectRatio(aspectRatio),
		fovRadians(fovRadians)
	{
	}

	glm::vec3 up = {0.f,1.f,0.f};

	float aspectRatio = 1;
	float fovRadians = glm::radians(70.f);

	float closePlane = 0.01f;
	float farPlane = 800.f;


	glm::dvec3 position = {};
	glm::vec3 viewDirection = {0,0,-1};

	glm::mat4x4 getProjectionMatrix();
	glm::dmat4x4 getProjectionMatrixDouble();
	glm::mat4x4 getViewMatrix();
	glm::mat4x4 getViewMatrixWithPosition();
	glm::dmat4x4 getViewMatrixWithPositionDouble();
	glm::mat4x4 getViewProjectionWithPositionMatrix();
	
	glm::dmat4x4 getViewProjectionWithPositionMatrixDouble();

	int getViewDirectionRotation()
	{
		return ::getViewDirectionRotation(viewDirection);
	}

	void rotateCamera(const glm::vec2 delta);
	float yaw = 0.f;
	float pitch = 0.f;

	void moveFPS(glm::vec3 direction);
	// The mouse position unrounded: rounded to whole pixels, a drift of
	// under a pixel up or left (959.9 read as 959) turned the camera a whole
	// pixel's worth while one down or right (960.4) was lost, so a mouse
	// resting under the hand could nudge the view in quarter-degree steps
	// (2026-11-25; found while chasing a leaf flicker it turned out not to
	// cause).
	void rotateFPS(glm::dvec2 mousePos, float speed, bool shouldMove);
	void rotateFPSController(glm::vec2 vector, float speed);
	glm::dvec2 lastMousePos = {};

	glm::mat4x4 lastFrameViewProjMatrix = getProjectionMatrix() * getViewMatrix();

	bool operator==(const Camera& other)
	{
		return
			(up == other.up)
			&& (aspectRatio == other.aspectRatio)
			&& (fovRadians == other.fovRadians)
			&& (closePlane == other.closePlane)
			&& (farPlane == other.farPlane)
			&& (position == other.position)
			&& (viewDirection == other.viewDirection)
			;
	};

	bool operator!=(const Camera& other)
	{
		return !(*this == other);
	};

	void decomposePosition(glm::vec3 &floatPart, glm::ivec3 &intPart);

	void decomposePosition(glm::vec3 &floatPart, glm::dvec3 in, glm::ivec3 &intPart);

};

void decomposePosition(glm::dvec3 in, glm::vec3 &floatPart, glm::ivec3 &intPart);
void decomposePosition(glm::dvec3 in, glm::vec4 &floatPart, glm::ivec4 &intPart);

glm::ivec3 from3DPointToBlock(glm::dvec3 in);


glm::mat4 lookAtSafe(glm::vec3 const &eye, glm::vec3 const &center, glm::vec3 const &upVec);

glm::dmat4 lookAtSafe(glm::dvec3 const &eye, glm::dvec3 const &center, glm::dvec3 const &upVec);


