#include "core/CrashLog.hpp"

#include "solar/core/Log.hpp"

#if defined(_WIN32)
	#define WIN32_LEAN_AND_MEAN
	#define NOMINMAX
	#include <windows.h>

	#include <dbghelp.h>

	#include <atomic>
	#include <cstdint>
	#include <string>
	#include <string_view>
#endif

namespace solar::log
{
#if defined(_WIN32)
	namespace
	{
		constexpr int maxFrames = 32;

		LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;

		// Crashing while writing about a crash would otherwise go round for ever
		std::atomic<bool> hasCrashed = false;

		std::string_view Describe(DWORD in_code)
		{
			switch (in_code)
			{
			case EXCEPTION_ACCESS_VIOLATION:
				return "it used memory that is not its own";

			case EXCEPTION_STACK_OVERFLOW:
				return "it ran out of stack";

			case EXCEPTION_INT_DIVIDE_BY_ZERO:
				return "it divided by zero";

			case EXCEPTION_ILLEGAL_INSTRUCTION:
				return "it ran an instruction this processor does not have";

			default:
				return "Windows stopped it";
			}
		}

		std::string_view FileNameOf(std::string_view in_path)
		{
			const size_t separator = in_path.find_last_of("\\/");
			return separator == std::string_view::npos ? in_path : in_path.substr(separator + 1);
		}

		// The function and line, or how far into which library when there is nothing to say which function it is
		std::string DescribeAddress(HANDLE in_process, DWORD64 in_address)
		{
			alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
			auto* const symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
			symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
			symbol->MaxNameLen = MAX_SYM_NAME;

			if (SymFromAddr(in_process, in_address, nullptr, symbol))
			{
				IMAGEHLP_LINE64 line{};
				line.SizeOfStruct = sizeof(line);
				DWORD offset = 0;

				if (SymGetLineFromAddr64(in_process, in_address, &offset, &line))
				{
					return text::Format("{} {}:{}", std::string_view(symbol->Name), FileNameOf(line.FileName), static_cast<uint32_t>(line.LineNumber));
				}

				return symbol->Name;
			}

			IMAGEHLP_MODULE64 library{};
			library.SizeOfStruct = sizeof(library);

			if (SymGetModuleInfo64(in_process, in_address, &library))
			{
				return text::Format("{} + 0x{:x}", std::string_view(library.ModuleName), static_cast<uint64_t>(in_address - library.BaseOfImage));
			}

			return text::Format("0x{:x}", static_cast<uint64_t>(in_address));
		}

		std::string DescribeStack(const CONTEXT& in_context)
		{
			std::string text;

	#if defined(_M_X64)
			const HANDLE process = GetCurrentProcess();
			SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
			SymInitialize(process, nullptr, TRUE);

			// Walking it changes the context
			CONTEXT context = in_context;
			STACKFRAME64 frame{};
			frame.AddrPC = { .Offset = context.Rip, .Mode = AddrModeFlat };
			frame.AddrFrame = { .Offset = context.Rbp, .Mode = AddrModeFlat };
			frame.AddrStack = { .Offset = context.Rsp, .Mode = AddrModeFlat };

			for (int index = 0; index < maxFrames; ++index)
			{
				if (StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) == FALSE ||
					frame.AddrPC.Offset == 0)
				{
					break;
				}

				// A caller's address is where it carries on, which can already be the next line
				text += "\n\t" + DescribeAddress(process, index == 0 ? frame.AddrPC.Offset : frame.AddrPC.Offset - 1);
			}
	#else
			(void)in_context;
	#endif

			return text;
		}

		LONG WINAPI OnCrash(EXCEPTION_POINTERS* in_exception)
		{
			if (hasCrashed.exchange(true) == false)
			{
				const DWORD code = in_exception->ExceptionRecord->ExceptionCode;

				// Said first and on its own, in case looking through the stack goes wrong too
				SOLAR_LOG_FATAL(CORE, "Crashed: {} (0x{:x})", Describe(code), static_cast<uint32_t>(code));
				SOLAR_LOG_FATAL(CORE, "It was in{}", DescribeStack(*in_exception->ContextRecord));
			}

			return previousFilter != nullptr ? previousFilter(in_exception) : EXCEPTION_CONTINUE_SEARCH;
		}
	}

	void LogCrashes()
	{
		previousFilter = SetUnhandledExceptionFilter(OnCrash);
	}
#else
	void LogCrashes()
	{
	}
#endif
}
