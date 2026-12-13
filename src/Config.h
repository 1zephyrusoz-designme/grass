#pragma once

#include <filesystem>

struct Settings
{
	bool  enabled = true;
	float radius = 48.0f;
	float bladeHeight = 55.0f;
	float pushStrength = 26.0f;
	float flattenStrength = 14.0f;
	float heightExponent = 1.5f;
	float maxDistance = 2500.0f;
	int   maxActors = 8;
	bool  affectPlayer = true;
	bool  affectNPCs = true;
	bool  affectDeadBodies = false;
};

// Missing file or missing keys just keep the defaults above.
Settings LoadSettings(const std::filesystem::path& a_path);
