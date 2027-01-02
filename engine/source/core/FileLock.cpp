#include "core/FileLock.hpp"

#ifdef _WIN32
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>

	#include <filesystem>
#else
	#include <fcntl.h>
	#include <sys/file.h>
	#include <unistd.h>
#endif

namespace solar
{
#ifdef _WIN32
FileLock::~FileLock()
{
	if (handle != nullptr)
	{
		CloseHandle(handle);
	}
}

bool FileLock::TryTake(const std::string& in_path)
{
	const std::filesystem::path path(std::u8string(in_path.begin(), in_path.end()));
	void* const opened = CreateFileW(
		path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr
	);

	if (opened == INVALID_HANDLE_VALUE)
	{
		return false;
	}

	handle = opened;

	return true;
}
#else
FileLock::~FileLock()
{
	if (handle >= 0)
	{
		close(handle);
	}
}

bool FileLock::TryTake(const std::string& in_path)
{
	const int opened = open(in_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);

	if (opened < 0)
	{
		return false;
	}

	if (flock(opened, LOCK_EX | LOCK_NB) != 0)
	{
		close(opened);
		return false;
	}

	handle = opened;

	return true;
}
#endif
}
