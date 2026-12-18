#include "app/profile_service.h"

#include "config/config_credentials.h"
#include "config/config_merge.h"
#include "config/config_service.h"
#include "config/config_validate.h"
#include "config/toml.h"
#include "core/log.h"
#include "util/string_utils.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace noctalia::profiles {

  namespace {
    constexpr Logger kLog("profile");
    constexpr auto kHyprWaitTimeout = std::chrono::seconds(10);

    std::string formatToml(const toml::table& table) {
      std::ostringstream out;
      out << toml::toml_formatter{
          table, toml::toml_formatter::default_flags & ~toml::format_flags::allow_literal_strings
      };
      return out.str();
    }

    std::string trimCopy(std::string_view value) {
      while (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.front() == '\r'
                                || value.front() == '\n')) {
        value.remove_prefix(1);
      }
      while (!value.empty()
             && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r' || value.back() == '\n')) {
        value.remove_suffix(1);
      }
      return std::string(value);
    }

    bool hyprSessionActive() {
      const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
      return sig != nullptr && sig[0] != '\0';
    }

    struct CaptureResult {
      bool ok = false;
      int exitCode = -1;
      std::string output;
    };

    CaptureResult runCapture(const std::string& command) {
      CaptureResult result;
      FILE* pipe = ::popen((command + " 2>&1").c_str(), "r");
      if (pipe == nullptr) {
        return result;
      }
      char buf[1024];
      while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
        result.output.append(buf);
      }
      const int status = ::pclose(pipe);
      if (status >= 0 && WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
      }
      result.ok = result.exitCode == 0;
      return result;
    }

    std::string hyprConfigErrors() {
      const auto result = runCapture("hyprctl configerrors");
      return result.ok ? result.output : std::string{};
    }

    bool runHyprReload() {
      const auto result = runCapture("hyprctl reload");
      return result.ok;
    }

    std::vector<std::string> linesOf(std::string_view text) {
      std::vector<std::string> lines;
      std::size_t start = 0;
      while (start <= text.size()) {
        const std::size_t end = text.find('\n', start);
        const std::string_view line =
            end == std::string_view::npos ? text.substr(start) : text.substr(start, end - start);
        const std::string trimmed = trimCopy(line);
        if (!trimmed.empty()) {
          lines.push_back(trimmed);
        }
        if (end == std::string_view::npos) {
          break;
        }
        start = end + 1;
      }
      return lines;
    }

    std::vector<std::string> newHyprErrors(std::string_view baseline, std::string_view current) {
      const auto baseLines = linesOf(baseline);
      std::vector<std::string> added;
      for (const auto& line : linesOf(current)) {
        if (std::ranges::find(baseLines, line) == baseLines.end()) {
          added.push_back(line);
        }
      }
      return added;
    }

    struct HyprStatus {
      bool present = false;
      std::string name;
      bool ok = false;
      std::string error;
    };

    HyprStatus readHyprStatus(const std::filesystem::path& path) {
      HyprStatus status;
      const auto raw = config::readStateString(path);
      if (!raw.has_value()) {
        return status;
      }
      status.present = true;
      std::size_t pos = 0;
      const std::string& line = *raw;
      while (pos < line.size()) {
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
          ++pos;
        }
        if (line.compare(pos, 5, "name=") == 0) {
          pos += 5;
          const std::size_t end = line.find_first_of(" \t", pos);
          status.name = line.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
          pos = end == std::string::npos ? line.size() : end;
        } else if (line.compare(pos, 3, "ok=") == 0) {
          status.ok = pos + 3 < line.size() && line[pos + 3] == '1';
          pos += 3;
          const std::size_t end = line.find_first_of(" \t", pos);
          pos = end == std::string::npos ? line.size() : end;
        } else if (line.compare(pos, 6, "error=") == 0) {
          status.error = line.substr(pos + 6);
          break;
        } else {
          const std::size_t end = line.find_first_of(" \t", pos);
          pos = end == std::string::npos ? line.size() : end;
        }
      }
      return status;
    }

    bool waitForHypr(
        const config::ConfigPaths& paths, std::string_view target, std::string_view baseline, std::string& error
    ) {
      const auto deadline = std::chrono::steady_clock::now() + kHyprWaitTimeout;
      while (true) {
        const HyprStatus status = readHyprStatus(paths.hyprStatusPath());
        if (status.present && status.name == target) {
          if (!status.ok) {
            error = "Hyprland rejected profile '" + std::string(target) + "': "
                + (status.error.empty() ? "load failed" : status.error);
            return false;
          }
          const auto added = newHyprErrors(baseline, hyprConfigErrors());
          if (!added.empty()) {
            error = "Hyprland reported new config errors after switching to '" + std::string(target)
                + "': " + added.front();
            return false;
          }
          return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
          error = "timed out waiting for Hyprland to apply profile '" + std::string(target)
              + "' (status file did not report ok)";
          return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }

    bool isProfileSourceFile(const std::string& name) {
      return name != "overrides" && name != "settings.toml" && name != "profile.toml";
    }

    bool copyTree(
        const std::filesystem::path& from, const std::filesystem::path& to, bool skipProfileNoise, std::string& error
    ) {
      std::error_code ec;
      std::filesystem::create_directories(to, ec);
      if (ec) {
        error = "failed to create " + to.string() + ": " + ec.message();
        return false;
      }
      std::filesystem::permissions(
          to, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec
      );
      if (!std::filesystem::is_directory(from, ec)) {
        return true;
      }
      for (const auto& entry : std::filesystem::directory_iterator(from, ec)) {
        if (ec) {
          error = "failed to read " + from.string() + ": " + ec.message();
          return false;
        }
        if (skipProfileNoise && !isProfileSourceFile(entry.path().filename().string())) {
          continue;
        }
        const auto dest = to / entry.path().filename();
        std::error_code typeEc;
        if (entry.is_symlink(typeEc)) {
          continue;
        }
        if (entry.is_directory(typeEc)) {
          if (!copyTree(entry.path(), dest, skipProfileNoise, error)) {
            return false;
          }
        } else if (entry.is_regular_file(typeEc)) {
          std::filesystem::copy_file(
              entry.path(), dest, std::filesystem::copy_options::overwrite_existing, ec
          );
          if (ec) {
            error = "failed to copy " + entry.path().string() + ": " + ec.message();
            return false;
          }
          std::filesystem::permissions(
              dest, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
              std::filesystem::perm_options::replace, ec
          );
        }
      }
      return true;
    }

    void audit(const config::ConfigPaths& paths, std::string_view from, std::string_view to,
               std::string_view result, std::string_view detail = {}) {
      (void)config::appendProfileAudit(paths, config::profileAuditLine(from, to, result, detail));
    }

    std::string readDescription(const std::filesystem::path& profileDir) {
      const auto meta = profileDir / "profile.toml";
      std::error_code ec;
      if (!std::filesystem::is_regular_file(meta, ec)) {
        return {};
      }
      try {
        const toml::table tbl = toml::parse_file(meta.string());
        if (auto desc = tbl["description"].value<std::string>()) {
          return *desc;
        }
        if (const auto* profile = tbl["profile"].as_table()) {
          if (auto desc = (*profile)["description"].value<std::string>()) {
            return *desc;
          }
        }
      } catch (const toml::parse_error&) {
      }
      return {};
    }

    bool writeProfileMetadata(
        const std::filesystem::path& profileDir, std::string_view name, std::string_view description, std::string& error
    ) {
      const std::string content = "name = \"" + std::string(name) + "\"\ndescription = \"" + std::string(description)
          + "\"\n";
      return config::writeSecureFile(profileDir / "profile.toml", content, 0600, &error);
    }

  } // namespace

  ProfileService::PathsInfo ProfileService::resolvePaths() const {
    PathsInfo info;
    if (m_config != nullptr) {
      info.paths = m_config->paths();
      info.pointerPresent = std::filesystem::exists(info.paths.pointerPath);
      return info;
    }
    info.paths = config::ConfigPaths::resolve();
    std::error_code ec;
    const auto pointer = info.paths.pointerPath;
    info.pointerPresent = std::filesystem::exists(pointer, ec);
    if (info.pointerPresent) {
      info.pointerValid = info.paths.pointerValid;
    }
    return info;
  }

  bool ProfileService::validateHyprLua(
      const config::ConfigPaths& base, std::string_view slug, std::string& error
  ) const {
    const auto hyprDir = base.hyprProfileDir(slug);
    const auto configLua = hyprDir / "config.lua";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(configLua, ec)) {
      error = "Hyprland profile '" + std::string(slug) + "' is missing " + configLua.string();
      return false;
    }
    // Use luac5.4 if present; absence is not fatal (the shell does not ship a Lua compiler).
    const bool hasLuac = std::system("command -v luac5.4 >/dev/null 2>&1") == 0;
    if (!hasLuac) {
      return true;
    }
    std::vector<std::filesystem::path> luaFiles;
    luaFiles.push_back(configLua);
    for (const auto& entry : std::filesystem::directory_iterator(hyprDir, ec)) {
      if (ec) {
        break;
      }
      if (entry.is_regular_file() && entry.path().extension() == ".lua" && entry.path() != configLua) {
        luaFiles.push_back(entry.path());
      }
    }
    for (const auto& file : luaFiles) {
      const auto result = runCapture("luac5.4 -p -- " + StringUtils::shellQuote(file.string()));
      if (!result.ok) {
        error = "Hyprland profile Lua syntax error in " + file.string() + ": " + trimCopy(result.output);
        return false;
      }
    }
    return true;
  }

  bool ProfileService::validateTarget(
      const config::ConfigPaths& base, std::string_view slug, std::string& error
  ) const {
    if (!config::isValidProfileSlug(slug)) {
      error = "invalid profile name '" + std::string(slug) + "' (use lowercase letters, digits, '_' or '-')";
      return false;
    }
    const auto profileDir = base.profileDir(slug);
    std::error_code ec;
    if (!std::filesystem::is_directory(profileDir, ec)) {
      error = "Noctalia profile '" + std::string(slug) + "' does not exist (" + profileDir.string() + ")";
      return false;
    }
    const auto hyprDir = base.hyprProfileDir(slug);
    if (!std::filesystem::is_directory(hyprDir, ec)) {
      error = "Hyprland profile '" + std::string(slug) + "' does not exist (" + hyprDir.string()
          + "); create it first or use 'noctalia profile create'";
      return false;
    }
    if (!validateHyprLua(base, slug, error)) {
      return false;
    }

    config::ConfigPaths targetPaths = base;
    targetPaths.setActiveProfile(slug);
    const auto stack = targetPaths.layerStack(config::systemConfigDirs());
    if (const auto includeError = config::captureExternalIncludeError(stack); includeError.has_value()) {
      error = *includeError;
      return false;
    }
    const auto versioned = config::validateVersionedLayers(stack);
    if (versioned.hasErrors()) {
      error = "profile '" + std::string(slug) + "' failed versioned-layer validation: "
          + versioned.entries.front().describe();
      return false;
    }
    const auto diag = config::validateConfigSources(stack, targetPaths.overridesPathFor(slug).string());
    if (diag.hasErrors()) {
      std::string detail;
      for (const auto& entry : diag.entries) {
        if (entry.severity != config::schema::Diagnostics::Severity::Error) {
          continue;
        }
        if (!detail.empty()) {
          detail += "; ";
        }
        detail += entry.describe();
        if (detail.size() > 600) {
          break;
        }
      }
      error = "profile '" + std::string(slug) + "' config is invalid: " + detail;
      return false;
    }
    return true;
  }

  ProfileResult ProfileService::applyPointerAndVerify(
      const config::ConfigPaths& base, std::string_view from, std::string_view to, bool offline,
      std::optional<std::string> previousLast, std::string& error
  ) {
    const bool hypr = hyprSessionActive();
    std::string baseline;
    if (hypr) {
      baseline = hyprConfigErrors();
      std::error_code ec;
      std::filesystem::remove(base.hyprStatusPath(), ec);
    }

    std::string writeError;
    if (!config::writeActiveProfile(base, to, &writeError)) {
      error = "failed to write active profile pointer: " + writeError;
      return {.ok = false, .error = error};
    }
    if (!config::writeStateString(base.lastProfilePath(), from, &writeError)) {
      error = "failed to write last-profile: " + writeError;
      (void)config::writeActiveProfile(base, from, nullptr);
      return {.ok = false, .error = error};
    }
    if (!offline && m_config != nullptr) {
      m_config->flushOverrides();
      m_config->rebindPathsForProfile();
    }

    if (hypr) {
      (void)runHyprReload();
      if (!waitForHypr(base, to, baseline, writeError)) {
        // Roll back both pointer and last-profile.
        (void)config::writeActiveProfile(base, from, nullptr);
        if (previousLast.has_value()) {
          (void)config::writeStateString(base.lastProfilePath(), *previousLast, nullptr);
        } else {
          std::error_code ec;
          std::filesystem::remove(base.lastProfilePath(), ec);
        }
        if (!offline && m_config != nullptr) {
          m_config->rebindPathsForProfile();
        }
        (void)runHyprReload();
        error = writeError + "; restored previous profile '" + std::string(from) + "'";
        return {.ok = false, .error = error};
      }
    }

    (void)config::writeStateString(base.appliedProfilePath(), to, nullptr);
    return {.ok = true};
  }

  ProfileResult ProfileService::switchTo(
      std::string_view target, bool offline, std::string_view auditAction
  ) {
    const auto info = resolvePaths();
    const auto base = info.paths;
    const std::string from = config::readActiveProfile(base.pointerPath).value_or("default");
    std::string error;
    if (!config::isValidProfileSlug(target)) {
      return {.ok = false, .error = "invalid profile name '" + std::string(target) + "'"};
    }
    auto lock = config::acquireProfileLock(base.lockPath(), std::chrono::milliseconds(5000), &error);
    if (!lock.has_value()) {
      audit(base, from, target, "fail", error);
      return {.ok = false, .error = error};
    }
    if (!validateTarget(base, target, error)) {
      audit(base, from, target, "fail", error);
      return {.ok = false, .error = error};
    }

    const auto previousLast = config::readStateString(base.lastProfilePath());
    const bool hypr = hyprSessionActive();
    const ProfileResult applied = applyPointerAndVerify(base, from, target, offline, previousLast, error);
    if (!applied.ok) {
      audit(base, from, target, "fail", error);
      return applied;
    }
    audit(base, from, target, "ok", std::string(auditAction));
    ProfileResult result;
    result.ok = true;
    if (hypr) {
      result.message = "profile '" + std::string(target) + "' applied";
    } else if (offline) {
      result.message = "profile '" + std::string(target) + "' selected; Hyprland is not running, applies next session";
    } else if (m_config != nullptr) {
      result.message = "profile '" + std::string(target)
          + "' applied in Noctalia; Hyprland is not running, its half applies next session";
    } else {
      result.message = "profile '" + std::string(target) + "' selected; applies next session";
    }
    return result;
  }

  ProfileResult ProfileService::use(std::string_view name, bool offline) {
    return switchTo(name, offline, "use");
  }

  ProfileResult ProfileService::rollback(bool offline) {
    const auto info = resolvePaths();
    const auto base = info.paths;
    const std::string current = config::readActiveProfile(base.pointerPath).value_or("default");
    const auto last = config::readStateString(base.lastProfilePath());
    std::string error;
    if (!last.has_value() || last->empty()) {
      error = "cannot roll back: last-profile is missing";
      audit(base, current, "?", "rollback-fail", error);
      return {.ok = false, .error = error};
    }
    if (!config::isValidProfileSlug(*last)) {
      error = "cannot roll back: last-profile contains invalid profile name '" + *last + "'";
      audit(base, current, *last, "rollback-fail", error);
      return {.ok = false, .error = error};
    }
    auto lock = config::acquireProfileLock(base.lockPath(), std::chrono::milliseconds(5000), &error);
    if (!lock.has_value()) {
      audit(base, current, *last, "rollback-fail", error);
      return {.ok = false, .error = error};
    }
    if (!validateTarget(base, *last, error)) {
      audit(base, current, *last, "rollback-fail", error);
      return {.ok = false, .error = error};
    }
    const std::string target = *last;
    const ProfileResult applied = applyPointerAndVerify(base, current, target, offline, current, error);
    if (!applied.ok) {
      audit(base, current, target, "rollback-fail", error);
      return applied;
    }
    audit(base, current, target, "rollback", "ok");
    ProfileResult result;
    result.ok = true;
    result.message = hyprSessionActive()
        ? "rolled back to profile '" + target + "'"
        : "rolled back to profile '" + target + "'; Hyprland is not running, applies next session";
    return result;
  }

  ProfileResult ProfileService::create(std::string_view name, std::string_view from, bool capture) {
    const auto info = resolvePaths();
    const auto base = info.paths;
    std::string error;
    if (!config::isValidProfileSlug(name)) {
      return {.ok = false, .error = "invalid profile name '" + std::string(name) + "'"};
    }
    auto lock = config::acquireProfileLock(base.lockPath(), std::chrono::milliseconds(5000), &error);
    if (!lock.has_value()) {
      return {.ok = false, .error = error};
    }
    std::error_code ec;
    const auto newProfileDir = base.profileDir(name);
    if (std::filesystem::exists(newProfileDir, ec)) {
      return {.ok = false, .error = "profile '" + std::string(name) + "' already exists"};
    }
    std::string source = from.empty() ? std::string("default") : std::string(from);
    const bool explicitSource = !from.empty();
    if (!config::isValidProfileSlug(source)) {
      return {.ok = false, .error = "invalid source profile name '" + source + "'"};
    }
    const auto sourceDir = base.profileDir(source);
    const bool sourceExists = std::filesystem::is_directory(sourceDir, ec);
    if (explicitSource && !sourceExists) {
      return {.ok = false, .error = "source profile '" + source + "' does not exist"};
    }
    if (capture) {
      if (!sourceExists) {
        return {.ok = false, .error = "capture source profile '" + source + "' does not exist"};
      }
      config::ConfigPaths sourcePaths = base;
      sourcePaths.setActiveProfile(source);
      const auto stack = sourcePaths.layerStack(config::systemConfigDirs());
      if (const auto includeError = config::captureExternalIncludeError(stack); includeError.has_value()) {
        return {.ok = false, .error = *includeError};
      }
      std::string mergeError;
      const std::string merged = ConfigService::buildMergedUserConfigFromPaths(
          sourcePaths, &mergeError, config::CredentialExportMode::Keep
      );
      if (!mergeError.empty()) {
        return {.ok = false, .error = "capture failed: " + mergeError};
      }
      toml::table table;
      try {
        table = toml::parse(merged);
      } catch (const toml::parse_error& e) {
        return {.ok = false, .error = std::string("capture failed to parse merged config: ") + e.what()};
      }
      config::sanitizeCapturedConfigTable(table);
      if (!config::ensurePrivateDir(newProfileDir, &error)) {
        return {.ok = false, .error = error};
      }
      const std::string content = formatToml(table) + "\n";
      if (!config::writeSecureFile(newProfileDir / "config.toml", content, 0600, &error)) {
        std::filesystem::remove_all(newProfileDir, ec);
        return {.ok = false, .error = error};
      }
    } else if (sourceExists) {
      if (!copyTree(sourceDir, newProfileDir, /*skipProfileNoise=*/true, error)) {
        std::filesystem::remove_all(newProfileDir, ec);
        return {.ok = false, .error = error};
      }
      if (!std::filesystem::exists(newProfileDir / "config.toml", ec)) {
        (void)config::writeSecureFile(
            newProfileDir / "config.toml", "# Noctalia profile " + std::string(name) + ".\n", 0600, nullptr
        );
      }
    } else {
      if (!config::ensurePrivateDir(newProfileDir, &error)) {
        return {.ok = false, .error = error};
      }
      (void)config::writeSecureFile(
          newProfileDir / "config.toml", "# Noctalia profile " + std::string(name) + ".\n", 0600, nullptr
      );
    }
    if (!writeProfileMetadata(newProfileDir, name, {}, error)) {
      std::filesystem::remove_all(newProfileDir, ec);
      return {.ok = false, .error = error};
    }

    // Clone the matching Hyprland profile, or config.default, or seed a minimal one.
    const auto newHyprDir = base.hyprProfileDir(name);
    if (!std::filesystem::exists(newHyprDir, ec)) {
      std::filesystem::path hyprSource;
      const auto sourceHypr = base.hyprProfileDir(source);
      if (sourceExists && std::filesystem::is_directory(sourceHypr, ec)) {
        hyprSource = sourceHypr;
      } else if (std::filesystem::is_directory(base.hyprProfileDir("default"), ec)) {
        hyprSource = base.hyprProfileDir("default");
      }
      if (!hyprSource.empty()) {
        if (!copyTree(hyprSource, newHyprDir, /*skipProfileNoise=*/false, error)) {
          return {.ok = false, .error = error};
        }
      } else {
        if (!config::ensurePrivateDir(newHyprDir, &error)) {
          return {.ok = false, .error = error};
        }
        (void)config::writeSecureFile(newHyprDir / "config.lua", "return {}\n", 0600, nullptr);
      }
    }
    audit(base, source, name, "create", capture ? "capture" : "clone");
    return {.ok = true, .message = "created profile '" + std::string(name) + "' from '" + source + "'"};
  }

  ProfileResult ProfileService::rename(std::string_view oldName, std::string_view newName) {
    const auto info = resolvePaths();
    const auto base = info.paths;
    std::string error;
    if (!config::isValidProfileSlug(oldName) || !config::isValidProfileSlug(newName)) {
      return {.ok = false, .error = "invalid profile name"};
    }
    auto lock = config::acquireProfileLock(base.lockPath(), std::chrono::milliseconds(5000), &error);
    if (!lock.has_value()) {
      return {.ok = false, .error = error};
    }
    std::error_code ec;
    const auto oldDir = base.profileDir(oldName);
    const auto newDir = base.profileDir(newName);
    if (!std::filesystem::is_directory(oldDir, ec)) {
      return {.ok = false, .error = "profile '" + std::string(oldName) + "' does not exist"};
    }
    if (std::filesystem::exists(newDir, ec)) {
      return {.ok = false, .error = "profile '" + std::string(newName) + "' already exists"};
    }
    const auto oldHypr = base.hyprProfileDir(oldName);
    const auto newHypr = base.hyprProfileDir(newName);
    if (std::filesystem::exists(newHypr, ec)) {
      return {.ok = false, .error = "Hyprland profile '" + std::string(newName) + "' already exists"};
    }
    std::filesystem::rename(oldDir, newDir, ec);
    if (ec) {
      return {.ok = false, .error = "failed to rename profile directory: " + ec.message()};
    }
    const bool hadHypr = std::filesystem::is_directory(oldHypr, ec);
    if (hadHypr) {
      std::filesystem::rename(oldHypr, newHypr, ec);
      if (ec) {
        std::error_code rollbackEc;
        std::filesystem::rename(newDir, oldDir, rollbackEc);
        return {.ok = false, .error = "failed to rename Hyprland profile directory: " + ec.message()};
      }
    }
    const auto active = config::readActiveProfile(base.pointerPath);
    if (active.has_value() && *active == oldName) {
      if (!config::writeActiveProfile(base, newName, &error)) {
        return {.ok = false, .error = "renamed directories but failed to update pointer: " + error};
      }
    }
    for (const auto& statePath : {base.lastProfilePath(), base.appliedProfilePath()}) {
      if (auto value = config::readStateString(statePath); value.has_value() && *value == oldName) {
        (void)config::writeStateString(statePath, newName, nullptr);
      }
    }
    if (m_config != nullptr && active.has_value() && *active == oldName) {
      m_config->rebindPathsForProfile();
    }
    audit(base, oldName, newName, "rename", "ok");
    return {.ok = true, .message = "renamed profile '" + std::string(oldName) + "' to '" + std::string(newName) + "'"};
  }

  ProfileResult ProfileService::remove(std::string_view name) {
    const auto info = resolvePaths();
    const auto base = info.paths;
    std::string error;
    if (!config::isValidProfileSlug(name)) {
      return {.ok = false, .error = "invalid profile name '" + std::string(name) + "'"};
    }
    auto lock = config::acquireProfileLock(base.lockPath(), std::chrono::milliseconds(5000), &error);
    if (!lock.has_value()) {
      return {.ok = false, .error = error};
    }
    std::error_code ec;
    const auto profileDir = base.profileDir(name);
    if (!std::filesystem::is_directory(profileDir, ec)) {
      return {.ok = false, .error = "profile '" + std::string(name) + "' does not exist"};
    }
    const auto active = config::readActiveProfile(base.pointerPath);
    if (active.has_value() && *active == name) {
      return {.ok = false, .error = "cannot delete active profile '" + std::string(name) + "'"};
    }
    if (auto last = config::readStateString(base.lastProfilePath()); last.has_value() && *last == name) {
      return {.ok = false, .error = "cannot delete rollback target profile '" + std::string(name) + "'"};
    }
    std::filesystem::remove_all(profileDir, ec);
    if (ec) {
      return {.ok = false, .error = "failed to remove profile directory: " + ec.message()};
    }
    const auto hyprDir = base.hyprProfileDir(name);
    if (std::filesystem::exists(hyprDir, ec)) {
      std::filesystem::remove_all(hyprDir, ec);
      if (ec) {
        return {.ok = false, .error = "removed Noctalia profile but failed to remove Hyprland profile: " + ec.message()};
      }
    }
    audit(base, std::string(name), "-", "delete", "ok");
    return {.ok = true, .message = "deleted profile '" + std::string(name) + "'"};
  }

  std::vector<ProfileInfo> ProfileService::list() const {
    const auto info = resolvePaths();
    const auto base = info.paths;
    const std::string active = config::readActiveProfile(base.pointerPath).value_or(base.activeProfile);
    const auto last = config::readStateString(base.lastProfilePath()).value_or("");
    std::vector<ProfileInfo> result;
    std::error_code ec;
    if (!std::filesystem::is_directory(base.profileRoot, ec)) {
      return result;
    }
    for (const auto& entry : std::filesystem::directory_iterator(base.profileRoot, ec)) {
      if (ec) {
        break;
      }
      if (!entry.is_directory()) {
        continue;
      }
      const std::string name = entry.path().filename().string();
      if (!config::isValidProfileSlug(name)) {
        continue;
      }
      ProfileInfo item;
      item.name = name;
      item.active = name == active;
      item.lastUsed = name == last;
      item.description = readDescription(entry.path());
      std::error_code hyprEc;
      item.hasHypr = std::filesystem::is_regular_file(base.hyprProfileDir(name) / "config.lua", hyprEc);
      result.push_back(std::move(item));
    }
    std::ranges::sort(result, {}, &ProfileInfo::name);
    return result;
  }

  std::string ProfileService::current() const {
    const auto base = resolvePaths().paths;
    return config::readActiveProfile(base.pointerPath).value_or(base.activeProfile);
  }

  std::string ProfileService::formatList(const std::vector<ProfileInfo>& profiles) {
    std::string out;
    for (const auto& p : profiles) {
      out += p.active ? "* " : "  ";
      out += p.name;
      if (p.active) {
        out += " [active]";
      }
      if (p.lastUsed) {
        out += " [last]";
      }
      out += p.hasHypr ? " hypr=yes" : " hypr=no";
      if (!p.description.empty()) {
        out += " - " + p.description;
      }
      out += "\n";
    }
    if (out.empty()) {
      return "(no profiles)\n";
    }
    return out;
  }

  void ProfileService::reconcileStartup() {
    const auto info = resolvePaths();
    const auto base = info.paths;
    std::string error;
    const auto lock = config::acquireProfileLock(base.lockPath(), std::chrono::milliseconds(5000), &error);
    if (!lock.has_value()) {
      kLog.warn("startup reconciliation skipped: {}", error);
      return;
    }
    const std::string pointer = config::readActiveProfile(base.pointerPath).value_or("default");
    const bool pointerWasValid = config::readActiveProfile(base.pointerPath).has_value();
    const HyprStatus status = readHyprStatus(base.hyprStatusPath());
    const std::string applied = config::readStateString(base.appliedProfilePath()).value_or("");
    const bool hyprOk = status.present && status.name == pointer && status.ok;
    const bool needsReconcile = !pointerWasValid || pointer != applied || !hyprOk;
    if (!needsReconcile) {
      return;
    }

    const bool hypr = hyprSessionActive();
    if (hypr && !hyprOk) {
      const auto last = config::readStateString(base.lastProfilePath());
      if (last.has_value() && *last != pointer && config::isValidProfileSlug(*last)
          && validateTarget(base, *last, error)) {
        std::string applyError;
        const ProfileResult restored =
            applyPointerAndVerify(base, pointer, *last, /*offline=*/false, pointer, applyError);
        if (restored.ok) {
          audit(base, pointer, *last, "reconcile-rollback", "restored last valid profile");
          kLog.warn("startup reconciliation restored profile '{}' (previous '{}' was rejected)", *last, pointer);
          return;
        }
        error = applyError;
      }
      audit(base, pointer, pointer, "reconcile-fail", error);
      kLog.warn("startup reconciliation could not restore a valid profile: {}", error);
    }

    if (m_config != nullptr) {
      m_config->rebindPathsForProfile();
    }
    if (hypr) {
      (void)runHyprReload();
    }
    (void)config::writeStateString(base.appliedProfilePath(), pointer, nullptr);
    audit(base, pointer, pointer, "reconcile", "forced re-apply");
    kLog.info("startup reconciliation re-applied profile '{}'", pointer);
  }

} // namespace noctalia::profiles
