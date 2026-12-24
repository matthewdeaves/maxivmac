/*
	mac_file.cpp

	.mac file parser, directory scanner, and validator.
*/

#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/model_defs.h"
#include "core/md5.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

std::string ResolveMacPath(std::string_view dataDir, std::string_view raw)
{
	if (!raw.empty() && raw[0] == '@')
		return std::string(dataDir) + "/" + std::string(raw.substr(1));
	return std::string(raw);
}

// Trim leading and trailing whitespace
static std::string_view trim(std::string_view s)
{
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
		s.remove_prefix(1);
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
		s.remove_suffix(1);
	return s;
}

// Parse booleans: true/false, yes/no, on/off, or 1/0.
static bool parseBoolSpec(std::string_view val, bool &outValue, std::string &errorOut)
{
	std::string lower;
	for (char c : val)
		lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	if (lower == "true" || lower == "yes" || lower == "on" || lower == "1")
	{
		outValue = true;
		return true;
	}
	if (lower == "false" || lower == "no" || lower == "off" || lower == "0")
	{
		outValue = false;
		return true;
	}

	errorOut = "invalid boolean (expected true/false, yes/no, on/off, or 1/0)";
	return false;
}

/* The command line option that a .mac key stands for, if it is one */
static const LaunchOption *FindMacOption(std::string_view key)
{
	for (const auto &o : LaunchOptions())
		// cppcheck-suppress returnDanglingLifetime ; the span views a static table
		if (o.macKey && key == o.macKey) return &o;
	return nullptr;
}

static bool ApplyMacOption(const LaunchOption &opt, std::string_view val, LaunchConfig &launch,
						   std::string &errorOut)
{
	if (!opt.set(launch, std::string(val), errorOut)) return false;
	if (launch.unknownModel.empty()) return true;
	errorOut = "unknown model '" + launch.unknownModel + "'";
	return false;
}

bool ParseMacFileFromString(std::string_view content, std::string_view path, MacFileEntry &out,
							std::string &errorOut)
{
	out = MacFileEntry{};
	errorOut.clear();
	out.page = "main";
	out.filePath = std::string(path);

	std::string contentStr(content);
	std::istringstream stream(contentStr);
	std::string line;
	int lineNum = 0;
	std::set<std::string> keys;
	LaunchConfig launch;

	while (std::getline(stream, line))
	{
		lineNum++;

		// Strip comments
		auto hashPos = line.find('#');
		if (hashPos != std::string::npos) line.erase(hashPos);

		auto trimmed = trim(std::string_view(line));
		if (trimmed.empty()) continue;

		// Split on first '='
		auto eqPos = trimmed.find('=');
		if (eqPos == std::string_view::npos)
		{
			errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": line missing '='";
			return false;
		}

		const std::string at = std::string(path) + ":" + std::to_string(lineNum) + ": ";
		auto key = trim(trimmed.substr(0, eqPos));
		auto val = trim(trimmed.substr(eqPos + 1));

		/* A key without a value, or given a second time, would be dropped
		   without a word.  disk is a list, as are the options that repeat. */
		const LaunchOption *opt = FindMacOption(key);
		const bool isList = key == "disk" || (opt && opt->kind == OptionKind::Repeated);
		const bool doubled = !isList && !keys.insert(std::string(key)).second;
		if (doubled || (val.empty() && key != "description"))
		{
			errorOut = at + std::string(key) + (doubled ? " is given twice" : " has no value");
			return false;
		}

		/* The launch settings are the command line's options, read by the same
		   code; the rest describe the entry itself. */
		if (opt)
		{
			if (!ApplyMacOption(*opt, val, launch, errorOut))
			{
				errorOut = at + errorOut;
				return false;
			}
		}
		else if (key == "name")
			out.name = std::string(val);
		else if (key == "description")
			out.description = std::string(val);
		else if (key == "page")
			out.page = std::string(val);
		else if (key == "icon")
			out.iconPath = std::string(val);
		else if (key == "disk")
			out.disks.emplace_back(val);
		else if (key == "active")
		{
			if (!parseBoolSpec(val, out.active, errorOut))
			{
				errorOut = at + errorOut;
				return false;
			}
		}
		else
		{
			errorOut = at + "unknown key '" + std::string(key) + "'";
			return false;
		}
	}

	out.model = launch.model;
	out.sharedDirs = launch.sharedDirs;
	out.serialA = launch.serialA;
	out.scsiTargets = launch.scsiTargets;
	out.eth = launch.eth;
	out.ethMac = launch.ethMac;
	out.ethLatency = launch.ethLatency;
	out.netRedirs = launch.netRedirs;
	out.ramOverrideMB = launch.ramMB;
	out.screenW = launch.screenW;
	out.screenH = launch.screenH;
	// a .mac entry without a depth has always meant 1 bpp
	if (launch.screenDepth != LaunchConfig::kScreenDepthDefault) out.screenDepth = launch.screenDepth;
	out.speed = launch.speed;

	if (out.name.empty())
	{
		errorOut = std::string(path) + ": missing required field 'name'";
		return false;
	}
	if (!launch.modelExplicit)
	{
		errorOut = std::string(path) + ": missing required field 'model'";
		return false;
	}

	return true;
}

bool ParseMacFile(std::string_view path, MacFileEntry &out, std::string &errorOut)
{
	std::string pathStr(path);
	std::ifstream f(pathStr);
	if (!f.is_open())
	{
		errorOut = std::string(path) + ": cannot open file";
		return false;
	}

	std::ostringstream ss;
	ss << f.rdbuf();
	std::string content = ss.str();
	if (!ParseMacFileFromString(content, path, out, errorOut)) return false;
	out.rawContent = content;
	return true;
}

std::vector<MacFileEntry> ScanMacDirectory(std::string_view dirPath)
{
	std::vector<MacFileEntry> entries;
	std::error_code ec;

	for (const auto &dirEntry : fs::directory_iterator(std::string(dirPath), ec))
	{
		if (!dirEntry.is_regular_file()) continue;
		if (dirEntry.path().extension() != ".mac") continue;

		MacFileEntry entry;
		std::string err;
		if (ParseMacFile(dirEntry.path().string(), entry, err))
		{
			entries.push_back(std::move(entry));
		}
		else
		{
			fprintf(stderr, "%s\n", err.c_str());
			/* Keep the entry so the Launcher can show it grayed out */
			entry.validationError = err;
			if (entry.name.empty()) entry.name = dirEntry.path().stem().string();
			entries.push_back(std::move(entry));
		}
	}

	// Sort by name for deterministic order
	std::sort(entries.begin(), entries.end(),
			  [](const MacFileEntry &a, const MacFileEntry &b) { return a.name < b.name; });

	return entries;
}

// Convert 16 raw MD5 bytes to a 32-char hex string
static std::string md5ToHex(const uint8_t digest[16])
{
	char buf[33];
	for (int i = 0; i < 16; i++)
		snprintf(buf + i * 2, 3, "%02x", digest[i]);
	buf[32] = '\0';
	return buf;
}

void ValidateMacEntry(MacFileEntry &entry, std::string_view dataDir)
{
	/* If the parser already flagged an error (e.g. unknown model),
	   keep it — there's nothing useful to validate. */
	if (!entry.validationError.empty()) return;

	entry.romAvailable = false;
	entry.allDisksAvailable = true;

	// Look up model's ROM info
	const ModelDef *def = ModelDefFor(entry.model);
	if (!def)
	{
		entry.validationError = "unknown model";
		return;
	}

	// Resolve ROM path
	std::string romPath = std::string(dataDir) + "/roms/" + std::string(def->rom.filename);
	if (!fs::exists(romPath))
	{
		entry.validationError = "ROM missing: " + std::string(def->rom.filename) +
								" (a .mac file takes it from " +
								(dataDir.empty() ? std::string("data") : std::string(dataDir)) +
								"/roms/)";
		return;
	}
	entry.romPath = romPath;

	// Check ROM MD5 if specified
	if (!def->rom.md5.empty())
	{
		uint8_t digest[16];
		if (!md5_file(romPath.c_str(), digest))
		{
			entry.validationError = "ROM file unreadable";
			return;
		}
		std::string hexDigest = md5ToHex(digest);
		if (hexDigest != def->rom.md5)
		{
			entry.validationError = "ROM checksum mismatch";
			return;
		}
	}
	entry.romAvailable = true;

	// Check disks
	for (const auto &disk : entry.disks)
	{
		std::string diskPath = ResolveMacPath(dataDir, disk);
		if (!fs::exists(diskPath))
		{
			entry.allDisksAvailable = false;
			entry.validationError = "disk missing: " + disk;
			return;
		}
	}

	// Resolve icon path (non-fatal if missing)
	if (!entry.iconPath.empty()) entry.iconPath = ResolveMacPath(dataDir, entry.iconPath);
}

std::string ResolveDataDir(std::string_view appParent)
{
	// 1. <appParent>/data/
	if (!appParent.empty())
	{
		std::string candidate = std::string(appParent) + "/data";
		if (fs::is_directory(candidate)) return candidate;
	}

	// 2. CWD/data/
	if (fs::is_directory("data")) return "data";

	return {};
}
