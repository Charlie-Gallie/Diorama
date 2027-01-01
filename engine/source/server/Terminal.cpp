#include "server/Terminal.hpp"

#include <array>
#include <cstddef>
#include <string_view>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#else
#include <unistd.h>
#endif

namespace solar
{
	namespace
	{
		// Nobody types this much without an Enter
		constexpr size_t mostLineBytes = 8 * 1024;

		// Further ones are dropped until those have been taken
		constexpr size_t mostLines = 1000;

		// Waits for more, and adds it to inout_text. False once there will never be any. Not through the standard library, as a
		// thread waiting in that holds a lock the process needs to end
#ifdef _WIN32
		bool ReadMore(std::string& inout_text)
		{
			const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
			DWORD mode = 0;

			if (input == nullptr || input == INVALID_HANDLE_VALUE)
			{
				return false;
			}

			// What is typed comes as UTF-16, or else in whichever of the old alphabets the computer is set to
			if (GetConsoleMode(input, &mode))
			{
				std::array<wchar_t, 1024> typed;
				DWORD count = 0;

				if (ReadConsoleW(input, typed.data(), static_cast<DWORD>(typed.size()), &count, nullptr) == FALSE)
				{
					return false;
				}

				std::array<char, 4 * 1024> text;
				const int bytes = WideCharToMultiByte(CP_UTF8, 0, typed.data(), static_cast<int>(count), text.data(), static_cast<int>(text.size()), nullptr, nullptr);
				inout_text.append(text.data(), static_cast<size_t>(bytes));
				return true;
			}

			std::array<char, 1024> text;
			DWORD count = 0;

			if (ReadFile(input, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) == FALSE || count == 0)
			{
				return false;
			}

			inout_text.append(text.data(), count);
			return true;
		}
#else
		bool ReadMore(std::string& inout_text)
		{
			std::array<char, 1024> text;
			const ssize_t count = read(STDIN_FILENO, text.data(), text.size());

			if (count <= 0)
			{
				return false;
			}

			inout_text.append(text.data(), static_cast<size_t>(count));
			return true;
		}
#endif
	}

	Terminal::Terminal() :
		shared(std::make_shared<Shared>())
	{
		std::thread([kept = shared] { Read(kept); }).detach();
	}

	std::vector<std::string> Terminal::TakeLines()
	{
		const std::lock_guard lock(shared->mutex);
		return std::exchange(shared->lines, {});
	}

	void Terminal::Read(const std::shared_ptr<Shared>& in_shared)
	{
		std::string text;
		bool isOpen = true;

		while (isOpen)
		{
			isOpen = ReadMore(text);

			// The last line of a file may not have an end
			if (isOpen == false && text.empty() == false)
			{
				text += '\n';
			}

			for (size_t end = text.find('\n'); end != std::string::npos; end = text.find('\n'))
			{
				std::string line = text.substr(0, end);
				text.erase(0, end + 1);

				if (line.ends_with('\r'))
				{
					line.pop_back();
				}

				const std::lock_guard lock(in_shared->mutex);

				if (line.empty() == false && in_shared->lines.size() < mostLines)
				{
					in_shared->lines.push_back(std::move(line));
				}
			}

			if (text.size() > mostLineBytes)
			{
				text.clear();
			}
		}
	}
}
