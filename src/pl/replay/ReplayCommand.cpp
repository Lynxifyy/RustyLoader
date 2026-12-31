/**
 * @file ReplayCommand.cpp
 * @brief `/replay` parsing.
 */

#include "pl/replay/ReplayCommand.hpp"

#include <cctype>

namespace pl::replay {
namespace {

constexpr std::string_view kCommand = "/replay";

std::string_view Trim(std::string_view text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) --end;
  return text.substr(begin, end - begin);
}

bool StartsWithIgnoreCase(std::string_view text, std::string_view prefix) {
  if (text.size() < prefix.size()) return false;
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    const auto a = static_cast<unsigned char>(text[i]);
    const auto b = static_cast<unsigned char>(prefix[i]);
    if (std::tolower(a) != std::tolower(b)) return false;
  }
  return true;
}

}  // namespace

ReplayCommand ParseReplayCommand(std::string_view line) {
  ReplayCommand command;
  const std::string_view trimmed = Trim(line);
  if (!StartsWithIgnoreCase(trimmed, kCommand)) return command;

  // `/replaybox` is not ours: the command word must end with the command or with a space.
  if (trimmed.size() > kCommand.size() &&
      std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])) == 0) {
    return command;
  }
  const std::string_view rest = Trim(trimmed.substr(kCommand.size()));

  std::string argument;
  argument.reserve(rest.size());
  for (const char c : rest) argument.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  command.argument = argument;

  if (argument.empty() || argument == "help") {
    command.verb = ReplayVerb::Help;
  } else if (argument == "start") {
    command.verb = ReplayVerb::Start;
  } else if (argument == "stop") {
    command.verb = ReplayVerb::Stop;
  } else if (argument == "status") {
    command.verb = ReplayVerb::Status;
  } else if (argument == "list") {
    command.verb = ReplayVerb::List;
  } else if (argument == "bookmark") {
    command.verb = ReplayVerb::Bookmark;
    command.argument.clear();
  } else if (argument.rfind("bookmark ", 0) == 0) {
    command.verb = ReplayVerb::Bookmark;
    command.argument = argument.substr(std::string_view("bookmark ").size());
  } else {
    command.verb = ReplayVerb::Help;
  }
  return command;
}

bool IsReplayCommand(std::string_view line) { return ParseReplayCommand(line).verb != ReplayVerb::None; }

std::string_view ReplayUsageLine() {
  return "Caramel replay: /replay start | stop | status | list | bookmark <name>";
}

}  // namespace pl::replay
