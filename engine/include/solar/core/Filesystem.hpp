#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "solar/core/Error.hpp"

namespace solar
{
namespace filesystem
{
struct Buffer;

// The contents of the buffer will be freed (if required)
[[nodiscard]] Error ReadFile(const char* in_path, Buffer& out_buffer);

// Replaces the whole file, beside the executable and never in the source tree unless the path is absolute. Written to
// one side and moved into place, so being stopped half way leaves the old file as it was
[[nodiscard]] Error WriteFile(const char* in_path, const void* in_data, size_t in_bytes);

// A folder of this user's own for the game to keep things in, which every build of it shares.
// Ends with a separator, and is empty if there is none.
std::string GetUserFolder(const char* in_gameName);

// Makes the folder and whatever is missing above it. The path has to be absolute.
[[nodiscard]] Error MakeFolder(const std::string& in_path);

// Gives a file another name. Both paths have to be absolute, and a file that has the new name is replaced.
[[nodiscard]] Error RenameFile(const std::string& in_path, const std::string& in_newPath);

// Nanoseconds since the epoch, for noticing that a file has been written since it was read.
// Resolved exactly as ReadFile resolves it, so a watcher cannot end up watching one file
// while the loader reads another
[[nodiscard]] Error GetModifiedTime(const char* in_path, int64_t& out_time);

// The newest modification time of a folder and everything inside it, all the way down, for
// noticing that anything in it has changed. Only to be compared with another from here, as it counts
// from a different moment than GetModifiedTime. Resolved exactly as ReadFile resolves a path.
// Folders called in_skipped are left out, with everything inside them.
[[nodiscard]] Error GetNewestModifiedTime(
	const char* in_directory,
	int64_t& out_time,
	std::string_view in_skipped = {}
);

// The names of the files in a folder that end in in_extension, in order and without it.
// Resolved exactly as ReadFile resolves a path.
[[nodiscard]] Error ListFiles(
	const char* in_directory,
	std::string_view in_extension,
	std::vector<std::string>& out_names
);

void FreeBuffer(Buffer& inout_buffer);

struct Buffer
{
	unsigned char* data = nullptr;
	size_t bytes = 0;

	~Buffer()
	{
		FreeBuffer(*this);
	}

	Buffer() = default;
	Buffer(const Buffer&) = delete;
	Buffer& operator=(const Buffer&) = delete;

	// The source is emptied field by field rather than through FreeBuffer, because that
	// frees - and what it would free is the allocation this object has just taken over
	Buffer(Buffer&& in_other) noexcept
	{
		data = in_other.data;
		bytes = in_other.bytes;

		in_other.data = nullptr;
		in_other.bytes = 0;
	}

	Buffer& operator=(Buffer&& in_other) noexcept
	{
		if (this != &in_other)
		{
			// Whatever this already held has to go before it is overwritten
			FreeBuffer(*this);

			data = in_other.data;
			bytes = in_other.bytes;

			in_other.data = nullptr;
			in_other.bytes = 0;
		}

		return *this;
	}
};
}
} // namespace solar and filesystem
