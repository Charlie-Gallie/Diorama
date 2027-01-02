#include "solar/core/Filesystem.hpp"

#include "solar/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>

namespace solar
{
namespace
{
// As UTF-8, which a plain string would not be taken for.
bool IsAbsolute(const std::string& in_path)
{
	return std::filesystem::path(std::u8string(in_path.begin(), in_path.end())).is_absolute();
}

// Dev builds look in the source tree first, so a model saved in MagicaVoxel is picked up by a
// running game rather than waiting for the next build to copy it across. Shipping has no
// source tree, so SOLAR_SOURCE_DIR is not defined there and this falls straight through.
// Anything the source tree does not have - compiled shaders, for one - falls through too
std::string ResolvePath(const char* in_path)
{
	// Already says exactly where it is, such as a dev build's module build folder
	if (IsAbsolute(in_path))
	{
		return in_path;
	}

	// SDL can give the path of where the program is executed from which apparently std:: can't
	// (though the execution path works bit differently for macOS).
	// SDL says "The returned path is guaranteed to end with a path separator" so no need to add it
	static const char* basePath = SDL_GetBasePath();

#ifdef SOLAR_SOURCE_DIR
	const std::string fromSource = SOLAR_SOURCE_DIR + std::string(in_path);

	SDL_PathInfo info{};

	if (SDL_GetPathInfo(fromSource.c_str(), &info))
	{
		return fromSource;
	}
#endif

	return basePath + std::string(in_path);
}
}

Error filesystem::ReadFile(const char* in_path, Buffer& out_buffer)
{
	const std::string fullPath = ResolvePath(in_path);
	const char* fullPathCstr = fullPath.c_str();

	// Clear contents if anything is contained
	FreeBuffer(out_buffer);

	out_buffer.data = static_cast<unsigned char*>(
		SDL_LoadFile(fullPathCstr, &out_buffer.bytes)
	);

	if (out_buffer.data == NULL)
	{
		SOLAR_LOG_ERR(
			CORE,
			"Failed to read file \"{}\": {}", fullPathCstr, SDL_GetError()
		);
		return Error::FILESYSTEM_FAILURE;
	}

	return Error::NONE;
}

Error filesystem::WriteFile(const char* in_path, const void* in_data, size_t in_bytes)
{
	const char* const basePath = SDL_GetBasePath();

	if (basePath == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "Failed to find where to write \"{}\": {}", in_path, SDL_GetError());
		return Error::FILESYSTEM_FAILURE;
	}

	const std::string fullPath = IsAbsolute(in_path) ? in_path : std::string(basePath) + in_path;
	const std::string temporaryPath = fullPath + ".tmp";

	if (SDL_SaveFile(temporaryPath.c_str(), in_data, in_bytes) == false || SDL_RenamePath(temporaryPath.c_str(), fullPath.c_str()) == false)
	{
		SOLAR_LOG_ERR(CORE, "Failed to write file \"{}\": {}", fullPath, SDL_GetError());
		return Error::FILESYSTEM_FAILURE;
	}

	return Error::NONE;
}

std::string filesystem::GetUserFolder(const char* in_gameName)
{
	char* const path = SDL_GetPrefPath(nullptr, in_gameName);

	if (path == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "Failed to find a folder for {}: {}", in_gameName, SDL_GetError());
		return {};
	}

	std::string folder = path;
	SDL_free(path);

	return folder;
}

Error filesystem::MakeFolder(const std::string& in_path)
{
	if (SDL_CreateDirectory(in_path.c_str()) == false)
	{
		SOLAR_LOG_ERR(CORE, "Failed to make the folder \"{}\": {}", in_path, SDL_GetError());
		return Error::FILESYSTEM_FAILURE;
	}

	return Error::NONE;
}

Error filesystem::RenameFile(const std::string& in_path, const std::string& in_newPath)
{
	if (SDL_RenamePath(in_path.c_str(), in_newPath.c_str()) == false)
	{
		SOLAR_LOG_ERR(CORE, "Failed to rename \"{}\": {}", in_path, SDL_GetError());
		return Error::FILESYSTEM_FAILURE;
	}

	return Error::NONE;
}

Error filesystem::GetModifiedTime(const char* in_path, int64_t& out_time)
{
	const std::string fullPath = ResolvePath(in_path);

	SDL_PathInfo info{};

	if (SDL_GetPathInfo(fullPath.c_str(), &info) == false)
	{
		// Not logged. A watcher asks this of every file every poll, and whether a missing file
		// matters is the caller's judgement rather than this function's
		return Error::FILESYSTEM_FAILURE;
	}

	out_time = static_cast<int64_t>(info.modify_time);

	return Error::NONE;
}

Error filesystem::GetNewestModifiedTime(const char* in_directory, int64_t& out_time, std::string_view in_skipped)
{
	const std::string fullPath = ResolvePath(in_directory);
	const std::filesystem::path folder(std::u8string(fullPath.begin(), fullPath.end()));

	std::error_code error;

	// The folder's own time counts too, and so do every subfolder's, because deleting a file
	// changes the time of the folder it was in and nothing else
	std::filesystem::file_time_type newest = std::filesystem::last_write_time(folder, error);

	if (error)
	{
		return Error::FILESYSTEM_FAILURE;
	}

	// Windows gives the times along with the names, which is about ten times faster than asking for each file's
	for (std::filesystem::recursive_directory_iterator entry(folder, error); !error && entry != std::filesystem::end(entry); entry.increment(error))
	{
		std::error_code unreadable;

		if (in_skipped.empty() == false && entry->is_directory(unreadable) && entry->path().filename() == in_skipped)
		{
			entry.disable_recursion_pending();
			continue;
		}

		const std::filesystem::file_time_type time = entry->last_write_time(unreadable);

		if (!unreadable)
		{
			newest = std::max(newest, time);
		}
	}

	if (error)
	{
		return Error::FILESYSTEM_FAILURE;
	}

	out_time = static_cast<int64_t>(newest.time_since_epoch().count());

	return Error::NONE;
}

Error filesystem::ListFiles(
	const char* in_directory,
	std::string_view in_extension,
	std::vector<std::string>& out_names
)
{
	const std::string fullPath = ResolvePath(in_directory);
	const std::filesystem::path folder(std::u8string(fullPath.begin(), fullPath.end()));

	std::error_code error;
	std::filesystem::directory_iterator entry(folder, error);

	out_names.clear();

	for (; !error && entry != std::filesystem::end(entry); entry.increment(error))
	{
		const std::u8string name = entry->path().filename().u8string();
		const std::string_view text(reinterpret_cast<const char*>(name.data()), name.size());

		if (text.ends_with(in_extension))
		{
			out_names.emplace_back(text.substr(0, text.size() - in_extension.size()));
		}
	}

	if (error)
	{
		SOLAR_LOG_ERR(CORE, "Failed to list the files in \"{}\": {}", fullPath, error.message());
		return Error::FILESYSTEM_FAILURE;
	}

	std::sort(out_names.begin(), out_names.end());

	return Error::NONE;
}

void filesystem::FreeBuffer(Buffer& inout_buffer)
{
	// SDL does nothing if it's null
	SDL_free(static_cast<void*>(inout_buffer.data));

	inout_buffer.bytes = 0;
	inout_buffer.data = nullptr;
}
}
