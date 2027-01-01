#include "ConsoleWindow.hpp"

#include "KeepOnScreen.hpp"
#include "solar/client/Console.hpp"
#include "solar/core/Log.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>

namespace solar::devtools
{
	namespace
	{
		// The time and the category before each message, in letters. The font is as wide for every letter
		constexpr int timeColumns = 9;
		constexpr int prefixColumns = timeColumns + 10;
		constexpr int leastTextColumns = 20;

		// What fits across the window of one line of the console. Every row is as high as the next, so only those in sight
		// have to be drawn
		struct Row
		{
			uint64_t line = 0;
			uint32_t start = 0;
			uint32_t length = 0;

			// Counts from 0 in each line, and whether the one before ended for lack of room rather than with a new line
			uint32_t index = 0;
			bool isWrapped = false;
		};

		struct View
		{
			std::deque<Row> rows;

			// What the rows were made with. They are all made again if any of it changes
			ConsoleSettings settings;
			std::string search;
			int columns = 0;

			// The first line that is not in them yet
			uint64_t nextLine = 0;

			ImGuiSelectionBasicStorage selection;
			std::array<char, 128> searchText{};

			// What is being typed, and whether to put the cursor there
			std::array<char, 1024> typed{};
			bool takesCursor = false;

			// The answer is at the bottom, wherever it was scrolled to
			bool goesToBottom = false;

			bool wasOpen = false;
		};

		ImGuiID IdOf(const Row& in_row)
		{
			return static_cast<ImGuiID>(in_row.line * 1024 + in_row.index);
		}

		// The bytes of in_text that fit in so many columns, breaking at a space if there is one
		size_t FindBreak(std::string_view in_text, int in_columns)
		{
			int columns = 0;
			size_t space = 0;

			for (size_t index = 0; index < in_text.size(); ++index)
			{
				// The rest of a letter that takes several bytes
				if ((static_cast<unsigned char>(in_text[index]) & 0xC0) == 0x80)
				{
					continue;
				}

				if (columns == in_columns)
				{
					return space > 0 ? space : index;
				}

				if (in_text[index] == ' ')
				{
					space = index + 1;
				}

				++columns;
			}

			return in_text.size();
		}

		void AddRows(const Console::Line& in_line, int in_columns, std::deque<Row>& inout_rows)
		{
			const std::string_view text = in_line.message.text;
			size_t start = 0;
			uint32_t index = 0;

			while (true)
			{
				const size_t end = std::min(text.find('\n', start), text.size());
				bool isWrapped = false;

				do
				{
					const size_t length = FindBreak(text.substr(start, end - start), in_columns);

					inout_rows.push_back({
						.line = in_line.number,
						.start = static_cast<uint32_t>(start),
						.length = static_cast<uint32_t>(length),
						.index = index++,
						.isWrapped = isWrapped,
					});

					start += length;
					isWrapped = true;
				} while (start < end);

				if (end == text.size())
				{
					return;
				}

				start = end + 1;
			}
		}

		const Console::Line& GetLine(const Console& in_console, const Row& in_row)
		{
			const std::deque<Console::Line>& lines = in_console.GetLines();
			return lines[static_cast<size_t>(in_row.line - lines.front().number)];
		}

		// Brings the rows up to date. Returns how many of the oldest went
		int UpdateRows(const Console& in_console, const ConsoleSettings& in_settings, int in_columns, View& inout_view)
		{
			const std::string_view search = inout_view.searchText.data();

			if (in_settings != inout_view.settings || search != inout_view.search || in_columns != inout_view.columns)
			{
				inout_view.settings = in_settings;
				inout_view.search = search;
				inout_view.columns = in_columns;
				inout_view.rows.clear();
				inout_view.nextLine = 0;
				inout_view.selection.Clear();
			}

			const std::deque<Console::Line>& lines = in_console.GetLines();
			int removed = 0;

			while (inout_view.rows.empty() == false && (lines.empty() || inout_view.rows.front().line < lines.front().number))
			{
				inout_view.rows.pop_front();
				++removed;
			}

			if (lines.empty())
			{
				return removed;
			}

			const uint64_t first = lines.front().number;

			for (size_t index = static_cast<size_t>(std::max(inout_view.nextLine, first) - first); index < lines.size(); ++index)
			{
				if (Console::IsShown(lines[index], in_settings, search))
				{
					// What was typed and its answers have the whole width
					AddRows(lines[index], in_columns + (lines[index].kind == Console::LineKind::LOG ? 0 : prefixColumns), inout_view.rows);
				}
			}

			inout_view.nextLine = lines.back().number + 1;

			return removed;
		}

		ImU32 ColourOf(const Console::Line& in_line)
		{
			if (in_line.kind == Console::LineKind::TYPED)
			{
				return IM_COL32(150, 200, 255, 255);
			}

			if (in_line.kind == Console::LineKind::REFUSAL)
			{
				return IM_COL32(255, 110, 100, 255);
			}

			switch (in_line.message.level)
			{
			case log::Level::TRACE:
				return IM_COL32(140, 140, 140, 255);

			case log::Level::WARN:
				return IM_COL32(255, 205, 90, 255);

			case log::Level::ERR:
			case log::Level::FATAL:
				return IM_COL32(255, 110, 100, 255);

			default:
				return IM_COL32(225, 225, 225, 255);
			}
		}

		// The rows that are selected as they read, without the breaks that are only there for lack of room
		void CopySelected(const Console& in_console, const View& in_view)
		{
			std::string text;
			const Row* previous = nullptr;

			for (const Row& row : in_view.rows)
			{
				if (in_view.selection.Contains(IdOf(row)) == false)
				{
					continue;
				}

				const Console::Line& line = GetLine(in_console, row);
				const bool continues = row.isWrapped && previous != nullptr && previous->line == row.line && previous->index + 1 == row.index;

				if (previous != nullptr && continues == false)
				{
					text += '\n';
				}

				if (row.index == 0 && line.kind == Console::LineKind::LOG)
				{
					text += line.message.time;
					text += ' ';
					text += log::GetName(line.message.category);
					text += ' ';
				}

				text.append(line.message.text, row.start, row.length);
				previous = &row;
			}

			if (text.empty() == false)
			{
				ImGui::SetClipboardText(text.c_str());
			}
		}

		void DrawRow(const Console& in_console, const Row& in_row, bool in_isSelected, float in_columnWidth)
		{
			const Console::Line& line = GetLine(in_console, in_row);
			const ImVec2 position = ImGui::GetCursorScreenPos();

			ImGui::PushID(static_cast<int>(IdOf(in_row)));
			ImGui::Selectable("##row", in_isSelected);

			if (line.message.place.empty() == false && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
			{
				ImGui::SetTooltip("%s", line.message.place.c_str());
			}

			ImGui::PopID();

			// Drawn over it rather than given to it, as "##" in a label means something to ImGui
			ImDrawList& drawList = *ImGui::GetWindowDrawList();
			const ImU32 quiet = ImGui::GetColorU32(ImGuiCol_TextDisabled);

			if (in_row.index == 0 && line.kind == Console::LineKind::LOG)
			{
				const std::string_view category = log::GetName(line.message.category);
				drawList.AddText(position, quiet, line.message.time.c_str());
				drawList.AddText(ImVec2(position.x + timeColumns * in_columnWidth, position.y), quiet, category.data(), category.data() + category.size());
			}

			const char* const text = line.message.text.data() + in_row.start;
			drawList.AddText(ImVec2(position.x + (line.kind == Console::LineKind::LOG ? prefixColumns * in_columnWidth : 0.0f), position.y), ColourOf(line), text, text + in_row.length);
		}

		void DrawFilters(Console& inout_console, ConsoleSettings& inout_settings, View& inout_view)
		{
			ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
			ImGui::InputTextWithHint("##search", "Search", inout_view.searchText.data(), inout_view.searchText.size(), ImGuiInputTextFlags_CallbackCharFilter, [](ImGuiInputTextCallbackData* in_data)
			{
				// The key that closes the console types one of these
				return in_data->EventChar == '`' ? 1 : 0;
			});

			ImGui::SameLine();

			if (ImGui::Button("Show"))
			{
				ImGui::OpenPopup("show");
			}

			if (ImGui::BeginPopup("show"))
			{
				ImGui::Checkbox("Details", &inout_settings.showDetails);
				ImGui::SetItemTooltip("Load times, sizes and the like, which otherwise only go to the log file");
				ImGui::Separator();

				for (int index = 0; index < static_cast<int>(log::Category::COUNT_); ++index)
				{
					const log::Category category = static_cast<log::Category>(index);

					if (bool* const shown = inout_settings.GetShown(category); shown != nullptr)
					{
						ImGui::Checkbox(log::GetName(category).data(), shown);
					}
				}

				ImGui::EndPopup();
			}

			ImGui::SameLine();

			if (ImGui::Button("Copy"))
			{
				CopySelected(inout_console, inout_view);
			}

			ImGui::SetItemTooltip("Copies the selected lines, as Ctrl+C does.\nClick, drag or Shift-click to select, Ctrl+A for all of them");
			ImGui::SameLine();

			if (ImGui::Button("Clear"))
			{
				inout_console.Clear();
			}
		}

		void DrawLines(const Console& in_console, const ConsoleSettings& in_settings, View& inout_view)
		{
			// Always with a scrollbar, as the rows are made to fit beside it
			// Leaves room for a line of help and the box to type in
			const float below = ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing();

			ImGui::BeginChild("lines", ImVec2(0.0f, -below), ImGuiChildFlags_Borders, ImGuiWindowFlags_AlwaysVerticalScrollbar);

			// Rows touch, so that there is nowhere between them to miss
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));

			const float columnWidth = ImGui::CalcTextSize("0").x;
			const int columns = std::max(static_cast<int>(ImGui::GetContentRegionAvail().x / columnWidth) - prefixColumns, leastTextColumns);
			const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
			const bool isAtBottom = inout_view.wasOpen == false || std::exchange(inout_view.goesToBottom, false) || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;

			const int removed = UpdateRows(in_console, in_settings, columns, inout_view);

			// What is being read stays where it is as the oldest go
			if (isAtBottom == false && removed > 0)
			{
				ImGui::SetScrollY(std::max(ImGui::GetScrollY() - static_cast<float>(removed) * rowHeight, 0.0f));
			}

			const int rowCount = static_cast<int>(inout_view.rows.size());

			inout_view.selection.UserData = &inout_view;
			inout_view.selection.AdapterIndexToStorageId = [](ImGuiSelectionBasicStorage* in_self, int in_index)
			{
				return IdOf(static_cast<const View*>(in_self->UserData)->rows[static_cast<size_t>(in_index)]);
			};

			ImGuiMultiSelectIO* selecting = ImGui::BeginMultiSelect(ImGuiMultiSelectFlags_BoxSelect1d | ImGuiMultiSelectFlags_ClearOnClickVoid, inout_view.selection.Size, rowCount);
			inout_view.selection.ApplyRequests(selecting);

			ImGuiListClipper clipper;
			clipper.Begin(rowCount, rowHeight);

			// Where a selection started has to be there for it to be extended
			if (selecting->RangeSrcItem >= 0 && selecting->RangeSrcItem < rowCount)
			{
				clipper.IncludeItemByIndex(static_cast<int>(selecting->RangeSrcItem));
			}

			while (clipper.Step())
			{
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
				{
					const Row& row = inout_view.rows[static_cast<size_t>(index)];
					ImGui::SetNextItemSelectionUserData(index);
					DrawRow(in_console, row, inout_view.selection.Contains(IdOf(row)), columnWidth);
				}
			}

			selecting = ImGui::EndMultiSelect();
			inout_view.selection.ApplyRequests(selecting);

			if (ImGui::IsWindowFocused() && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C))
			{
				CopySelected(in_console, inout_view);
			}

			// Only if it was there already, so scrolling up to read something is not undone by the next line
			if (isAtBottom)
			{
				ImGui::SetScrollHereY(1.0f);
			}

			ImGui::PopStyleVar();
			ImGui::EndChild();
		}

		int OnInput(ImGuiInputTextCallbackData* in_data)
		{
			// The key that closes the console types this
			if (in_data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter)
			{
				return in_data->EventChar == '`' ? 1 : 0;
			}

			Console& console = *static_cast<Console*>(in_data->UserData);
			const std::string before(in_data->Buf, static_cast<size_t>(in_data->BufTextLen));
			std::string text = before;

			if (in_data->EventFlag == ImGuiInputTextFlags_CallbackCompletion)
			{
				console.Complete(text);
			}
			else if (in_data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
			{
				text = in_data->EventKey == ImGuiKey_UpArrow ? console.GoBack(before) : console.GoForward(before);
			}

			if (text != before)
			{
				in_data->DeleteChars(0, in_data->BufTextLen);
				in_data->InsertChars(0, text.c_str(), text.c_str() + text.size());
			}

			return 0;
		}

		void DrawInput(Console& inout_console, View& inout_view)
		{
			const std::string hint = inout_console.GetHint(inout_view.typed.data());

			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TextUnformatted(hint.empty() ? "Tab finishes it, up goes back" : hint.c_str());
			ImGui::PopStyleColor();

			if (inout_view.takesCursor)
			{
				ImGui::SetKeyboardFocusHere();
				inout_view.takesCursor = false;
			}

			constexpr ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCharFilter |
				ImGuiInputTextFlags_CallbackCompletion | ImGuiInputTextFlags_CallbackHistory;

			ImGui::SetNextItemWidth(-1.0f);

			if (ImGui::InputTextWithHint("##typed", "Type a command, such as help", inout_view.typed.data(), inout_view.typed.size(), flags, OnInput, &inout_console))
			{
				inout_console.Type(inout_view.typed.data());
				inout_view.typed[0] = '\0';

				// Or the next one would have to be clicked for
				inout_view.takesCursor = true;
				inout_view.goesToBottom = true;
			}
		}
	}

	void DrawConsoleWindow(Console& inout_console, ConsoleSettings& inout_settings)
	{
		static View view;

		if (inout_console.isOpen == false)
		{
			view.wasOpen = false;
			return;
		}

		const ImGuiViewport* const viewport = ImGui::GetMainViewport();
		const ImVec2 size(viewport->WorkSize.x * 0.5f, viewport->WorkSize.y * 0.4f);

		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 10.0f, viewport->WorkPos.y + viewport->WorkSize.y - size.y - 10.0f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);

		if (view.wasOpen == false)
		{
			ImGui::SetNextWindowFocus();
			view.takesCursor = true;
		}

		const bool isVisible = ImGui::Begin("Console", &inout_console.isOpen);
		const bool isFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

		KeepOnScreen();

		if (isVisible)
		{
			DrawFilters(inout_console, inout_settings, view);
			DrawLines(inout_console, inout_settings, view);
			DrawInput(inout_console, view);
			view.wasOpen = true;
		}

		// Whatever was clicked last, but not in the middle of typing somewhere else, and a list with the filters in it closes first
		const bool isTypingElsewhere = isFocused == false && ImGui::GetIO().WantTextInput;

		if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && isTypingElsewhere == false && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) == false)
		{
			inout_console.isOpen = false;
		}

		ImGui::End();

		// Keys are for the console for as long as it was the last thing clicked. Clicking the world gives them back
		if (isFocused && inout_console.isOpen)
		{
			ImGui::SetNextFrameWantCaptureKeyboard(true);
		}
	}
}
