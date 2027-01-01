#include "core/LogFile.hpp"

#include "solar/text/Format.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

namespace solar::log
{
	namespace
	{
		// Counting the one being written
		constexpr size_t maxFiles = 10;

		// A module can log as much as it likes, so without this one left running could fill the disk. A run
		// takes up twice this at most
		constexpr size_t maxFileBytes = 10 * 1024 * 1024;

		std::filesystem::path FromUtf8(std::string_view in_text)
		{
			return std::filesystem::path(std::u8string(in_text.begin(), in_text.end()));
		}

		// Names sort by when the run started
		std::string MakeFileName(std::string_view in_name)
		{
			SDL_Time now = 0;
			SDL_DateTime date{};
			SDL_GetCurrentTime(&now);
			SDL_TimeToDateTime(now, &date, true);

			const auto twoDigits = [](int in_value)
			{
				return text::Format("{}{}", in_value / 10, in_value % 10);
			};

			return text::Format(
				"{} {}-{}-{} {}-{}-{}",
				in_name, date.year, twoDigits(date.month), twoDigits(date.day), twoDigits(date.hour), twoDigits(date.minute), twoDigits(date.second)
			);
		}

		// Leaves room for one more. Only files called in_name are touched, so the client and the server each keep their own
		void RemoveOldFiles(const std::filesystem::path& in_folder, std::string_view in_name)
		{
			const std::filesystem::path::string_type start = FromUtf8(text::Format("{} ", in_name)).native();
			std::vector<std::filesystem::path> files;
			std::error_code error;

			for (std::filesystem::directory_iterator entry(in_folder, error); !error && entry != std::filesystem::end(entry); entry.increment(error))
			{
				if (entry->path().filename().native().starts_with(start) && entry->path().extension() == ".log")
				{
					files.push_back(entry->path());
				}
			}

			std::sort(files.begin(), files.end(), std::greater<>());

			for (size_t index = maxFiles - 1; index < files.size(); ++index)
			{
				// One that another program has open stays until next time
				std::filesystem::remove(files[index], error);
			}
		}
	}

	bool LogFile::Open(std::string_view in_name)
	{
		const char* const basePath = SDL_GetBasePath();

		if (basePath == nullptr)
		{
			return false;
		}

		const std::filesystem::path folder = FromUtf8(basePath) / "logs";
		std::error_code error;
		std::filesystem::create_directories(folder, error);

		if (error)
		{
			return false;
		}

		RemoveOldFiles(folder, in_name);

		const std::string name = MakeFileName(in_name);
		path = folder / FromUtf8(name + ".log");

		// Two started in the same second
		for (int number = 2; std::filesystem::exists(path, error); ++number)
		{
			path = folder / FromUtf8(text::Format("{} {}.log", name, number));
		}

		file.open(path, std::ios::binary);

		return file.is_open();
	}

	void LogFile::sink_it_(const spdlog::details::log_msg& in_message)
	{
		spdlog::memory_buf_t line;
		formatter_->format(in_message, line);

		if (size + line.size() > maxFileBytes)
		{
			StartAgain();
		}

		file.write(line.data(), static_cast<std::streamsize>(line.size()));
		size += line.size();
	}

	void LogFile::flush_()
	{
		file.flush();
	}

	void LogFile::StartAgain()
	{
		file.close();

		std::filesystem::path earlier = path;
		earlier.replace_filename(path.stem() += " (earlier).log");

		std::error_code error;
		std::filesystem::rename(path, earlier, error);

		file.clear();
		file.open(path, std::ios::binary);
		size = 0;
	}
}
