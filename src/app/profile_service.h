#pragma once

#include "config/config_paths.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ConfigService;

namespace noctalia::profiles {

  struct ProfileResult {
    bool ok = false;
    std::string message;
    std::string error;
  };

  struct ProfileInfo {
    std::string name;
    std::string description;
    bool lastUsed = false;
    bool active = false;
    bool hasHypr = false;
  };

  // Owns every active-profile pointer write and the switch transaction. Works
  // without a ConfigService (offline CLI), in which case it only touches files.
  class ProfileService {
  public:
    explicit ProfileService(ConfigService* config = nullptr) : m_config(config) {}

    [[nodiscard]] std::vector<ProfileInfo> list() const;
    [[nodiscard]] std::string current() const;

    ProfileResult use(std::string_view name, bool offline = false);
    ProfileResult rollback(bool offline = false);
    ProfileResult create(std::string_view name, std::string_view from = {}, bool capture = false);
    ProfileResult rename(std::string_view oldName, std::string_view newName);
    ProfileResult remove(std::string_view name);

    // Called once at daemon startup before normal operation.
    void reconcileStartup();

    static std::string formatList(const std::vector<ProfileInfo>& profiles);

  private:
    struct PathsInfo {
      config::ConfigPaths paths;
      bool pointerPresent = false;
      bool pointerValid = true;
    };

    [[nodiscard]] PathsInfo resolvePaths() const;
    [[nodiscard]] bool validateTarget(
        const config::ConfigPaths& base, std::string_view slug, std::string& error
    ) const;
    [[nodiscard]] bool validateHyprLua(
        const config::ConfigPaths& base, std::string_view slug, std::string& error
    ) const;
    ProfileResult switchTo(std::string_view target, bool offline, std::string_view auditAction);
    ProfileResult applyPointerAndVerify(
        const config::ConfigPaths& base, std::string_view from, std::string_view to, bool offline,
        std::optional<std::string> previousLast, std::string& error
    );

    ConfigService* m_config = nullptr;
  };

} // namespace noctalia::profiles
