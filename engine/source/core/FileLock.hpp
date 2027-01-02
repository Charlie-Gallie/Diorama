#pragma once

#include <string>

namespace solar
{
// Claims something for this process by holding a file open that no other can open.
// It ends with the process however that goes, so a crash leaves nothing claimed.
class FileLock
{
public:
	FileLock() = default;
	~FileLock();

	FileLock(const FileLock&) = delete;
	FileLock& operator=(const FileLock&) = delete;

	// Makes the file if there is none. False if another process has it, or it cannot be made.
	[[nodiscard]] bool TryTake(const std::string& in_path);

private:
#ifdef _WIN32
	void* handle = nullptr;
#else
	int handle = -1;
#endif
};
}
