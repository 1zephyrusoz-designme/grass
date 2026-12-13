#include "Config.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <string>

namespace
{
	std::string Trim(std::string a_s)
	{
		auto notSpace = [](unsigned char c) { return !std::isspace(c); };
		a_s.erase(a_s.begin(), std::find_if(a_s.begin(), a_s.end(), notSpace));
		a_s.erase(std::find_if(a_s.rbegin(), a_s.rend(), notSpace).base(), a_s.end());
		return a_s;
	}

	std::string Lower(std::string a_s)
	{
		std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_s;
	}

	bool ParseBool(const std::string& a_v, bool a_default)
	{
		const auto v = Lower(a_v);
		if (v == "1" || v == "true" || v == "yes" || v == "on") {
			return true;
		}
		if (v == "0" || v == "false" || v == "no" || v == "off") {
			return false;
		}
		return a_default;
	}

	float ParseFloat(const std::string& a_v, float a_default)
	{
		char* end = nullptr;
		const float f = std::strtof(a_v.c_str(), &end);
		return (end != a_v.c_str()) ? f : a_default;
	}
}

Settings LoadSettings(const std::filesystem::path& a_path)
{
	Settings s;
	std::ifstream in(a_path);
	if (!in.is_open()) {
		return s;
	}

	std::string line;
	while (std::getline(in, line)) {
		const auto semi = line.find(';');
		if (semi != std::string::npos) {
			line.erase(semi);
		}
		line = Trim(line);
		if (line.empty() || line.front() == '[' || line.front() == '#') {
			continue;
		}
		const auto eq = line.find('=');
		if (eq == std::string::npos) {
			continue;
		}
		const auto key = Lower(Trim(line.substr(0, eq)));
		const auto val = Trim(line.substr(eq + 1));

		if (key == "benabled") s.enabled = ParseBool(val, s.enabled);
		else if (key == "fradius") s.radius = ParseFloat(val, s.radius);
		else if (key == "fbladeheight") s.bladeHeight = ParseFloat(val, s.bladeHeight);
		else if (key == "fpushstrength") s.pushStrength = ParseFloat(val, s.pushStrength);
		else if (key == "fflattenstrength") s.flattenStrength = ParseFloat(val, s.flattenStrength);
		else if (key == "fheightexponent") s.heightExponent = ParseFloat(val, s.heightExponent);
		else if (key == "fmaxdistance") s.maxDistance = ParseFloat(val, s.maxDistance);
		else if (key == "imaxactors") s.maxActors = static_cast<int>(ParseFloat(val, static_cast<float>(s.maxActors)));
		else if (key == "baffectplayer") s.affectPlayer = ParseBool(val, s.affectPlayer);
		else if (key == "baffectnpcs") s.affectNPCs = ParseBool(val, s.affectNPCs);
		else if (key == "baffectdeadbodies") s.affectDeadBodies = ParseBool(val, s.affectDeadBodies);
	}

	s.radius = std::clamp(s.radius, 1.0f, 400.0f);
	s.bladeHeight = std::clamp(s.bladeHeight, 1.0f, 400.0f);
	s.heightExponent = std::clamp(s.heightExponent, 0.1f, 8.0f);
	s.maxActors = std::clamp(s.maxActors, 1, 16);
	return s;
}
