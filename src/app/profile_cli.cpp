#include "app/profile_cli.h"

#include "app/profile_service.h"
#include "cli/help.h"
#include "cli/parse.h"
#include "cli/schema_profile.h"
#include "ipc/ipc_client.h"
#include "util/string_utils.h"

#include <cstdio>
#include <print>
#include <string>
#include <string_view>

namespace noctalia::profiles {

  namespace {
    int report(const ProfileResult& result) {
      if (!result.ok) {
        std::println(stderr, "error: {}", result.error);
        return 1;
      }
      if (!result.message.empty()) {
        std::println("{}", result.message);
      }
      return 0;
    }

    int sendOrReport(const std::string& command, bool supportsOfflineHint) {
      if (!IpcClient::reachable()) {
        std::println(stderr, "error: noctalia is not running");
        if (supportsOfflineHint) {
          std::println(stderr, "hint: run with --offline (e.g. 'noctalia profile use <name> --offline') to switch files without the daemon");
        }
        return 1;
      }
      return IpcClient::send(command);
    }
  } // namespace

  int runCli(int argc, char* argv[]) {
    if (argc < 3 || std::string_view(argv[2]) == "--help" || std::string_view(argv[2]) == "-h") {
      std::print("{}", cli::renderHelp(cli::kProfileCmd, "noctalia profile"));
      return argc < 3 ? 1 : 0;
    }

    const std::string_view sub = argv[2];
    const std::string path = "noctalia profile " + std::string(sub);

    bool helpHandled = false;
    const auto parse = [&](const cli::Command& command) -> std::optional<cli::ParsedArgs> {
      auto parsed = cli::parseOrReport(
          command, path, std::span<char* const>{argv + 3, static_cast<std::size_t>(argc - 3)}
      );
      if (!parsed) {
        return std::nullopt;
      }
      if (parsed->helpRequested) {
        std::print("{}", cli::renderHelp(command, path));
        helpHandled = true;
        return std::nullopt;
      }
      return parsed;
    };

    if (sub == "list") {
      auto parsed = parse(cli::kProfileListCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      std::fputs(ProfileService::formatList(ProfileService(nullptr).list()).c_str(), stdout);
      return 0;
    }
    if (sub == "current") {
      auto parsed = parse(cli::kProfileCurrentCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      std::println("{}", ProfileService(nullptr).current());
      return 0;
    }
    if (sub == "use") {
      auto parsed = parse(cli::kProfileUseCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      if (parsed->positionals.empty()) {
        std::println(stderr, "error: profile use requires <name>");
        return 1;
      }
      const std::string name(parsed->positionals.front());
      if (parsed->has("--offline")) {
        return report(ProfileService(nullptr).use(name, /*offline=*/true));
      }
      return sendOrReport("profile-use " + name, /*supportsOfflineHint=*/true);
    }
    if (sub == "rollback") {
      auto parsed = parse(cli::kProfileRollbackCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      if (parsed->has("--offline")) {
        return report(ProfileService(nullptr).rollback(/*offline=*/true));
      }
      return sendOrReport("profile-rollback", /*supportsOfflineHint=*/true);
    }
    if (sub == "create") {
      auto parsed = parse(cli::kProfileCreateCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      if (parsed->positionals.empty()) {
        std::println(stderr, "error: profile create requires <name>");
        return 1;
      }
      std::string command = "profile-create " + std::string(parsed->positionals.front());
      if (parsed->has("--from")) {
        command += " --from " + std::string(parsed->value("--from"));
      }
      if (parsed->has("--capture")) {
        command += " --capture";
      }
      return sendOrReport(command, /*supportsOfflineHint=*/false);
    }
    if (sub == "rename") {
      auto parsed = parse(cli::kProfileRenameCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      if (parsed->positionals.size() != 2) {
        std::println(stderr, "error: profile rename requires <old> <new>");
        return 1;
      }
      return sendOrReport(
          "profile-rename " + std::string(parsed->positionals[0]) + " " + std::string(parsed->positionals[1]),
          /*supportsOfflineHint=*/false
      );
    }
    if (sub == "delete") {
      auto parsed = parse(cli::kProfileDeleteCmd);
      if (!parsed) {
        return helpHandled ? 0 : 1;
      }
      if (parsed->positionals.empty()) {
        std::println(stderr, "error: profile delete requires <name>");
        return 1;
      }
      return sendOrReport("profile-delete " + std::string(parsed->positionals.front()), /*supportsOfflineHint=*/false);
    }

    std::println(stderr, "error: unknown command: {}", sub);
    std::println(stderr, "Run 'noctalia profile --help' for usage.");
    return 1;
  }

} // namespace noctalia::profiles
