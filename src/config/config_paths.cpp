#include "config/config_paths.h"

#include "config/config_credentials.h"
#include "config/config_origins.h"
#include "util/file_utils.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <iterator>
#include <ranges>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <format>
#include <system_error>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace noctalia::config {

  namespace {
    std::atomic<unsigned long long> gTempCounter{0};

    bool isPathUnder(const std::filesystem::path& root, const std::filesystem::path& candidate) {
      std::error_code ec;
      const auto canonRoot = std::filesystem::weakly_canonical(root, ec);
      const auto rootNorm = ec ? root.lexically_normal() : canonRoot;
      ec.clear();
      const auto canonCand = std::filesystem::weakly_canonical(candidate, ec);
      const auto candNorm = ec ? candidate.lexically_normal() : canonCand;
      auto rIt = rootNorm.begin();
      auto cIt = candNorm.begin();
      for (; rIt != rootNorm.end(); ++rIt, ++cIt) {
        if (cIt == candNorm.end() || *rIt != *cIt) {
          return false;
        }
      }
      return true;
    }

    bool underSoftwareRoot(const std::filesystem::path& dir) {
      std::error_code ec;
      auto canon = std::filesystem::weakly_canonical(dir, ec);
      if (ec) {
        canon = dir.lexically_normal();
      }
      return std::ranges::any_of(canon, [](const std::filesystem::path& part) { return part == "software"; });
    }

    std::string errnoMessage(std::string_view what) {
      return std::format("{}: {}", what, std::strerror(errno));
    }

    bool writeAllFd(int fd, std::string_view content) {
      const char* data = content.data();
      std::size_t remaining = content.size();
      while (remaining > 0) {
        const ssize_t n = ::write(fd, data, remaining);
        if (n > 0) {
          data += static_cast<std::size_t>(n);
          remaining -= static_cast<std::size_t>(n);
          continue;
        }
        if (n < 0 && errno == EINTR) {
          continue;
        }
        return false;
      }
      return true;
    }

    bool isExternalPathString(std::string_view value) {
      if (value.empty()) {
        return false;
      }
      if (value.front() == '/' || value.front() == '~' || value.front() == '$') {
        return true;
      }
      const std::filesystem::path p{std::string(value)};
      return std::ranges::any_of(p, [](const std::filesystem::path& part) { return part == ".."; });
    }

    std::string utcNow() {
      const std::time_t now = std::time(nullptr);
      std::tm tm{};
      gmtime_r(&now, &tm);
      char buf[32]{};
      std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
      return buf;
    }

    void scrubValue(toml::node& node);

    void scrubTable(toml::table& tbl) {
      std::vector<std::string> eraseKeys;
      for (auto& [key, node] : tbl) {
        const std::string_view k = key.str();
        if (k == "credential_source" || k == "password_file" || k == "key_source" || k == "key_file"
            || k == "pre_hook" || k == "post_hook" || k == "post_action") {
          eraseKeys.push_back(std::string(k));
          continue;
        }
        if ((k == "input_path" || k == "input_path_modes" || k == "output_path" || k == "output_path_dynamic")) {
          if (const auto* s = node.as_string()) {
            if (isExternalPathString(s->get())) {
              eraseKeys.push_back(std::string(k));
              continue;
            }
          } else if (const auto* arr = node.as_array()) {
            const bool external = std::ranges::any_of(*arr, [](const toml::node& item) {
              const auto* itemStr = item.as_string();
              return itemStr != nullptr && isExternalPathString(itemStr->get());
            });
            if (external) {
              eraseKeys.push_back(std::string(k));
              continue;
            }
          } else if (auto* sub = node.as_table()) {
            for (auto& [sk, sv] : *sub) {
              if (const auto* subStr = sv.as_string(); subStr != nullptr && isExternalPathString(subStr->get())) {
                eraseKeys.push_back(std::string(k));
                break;
              }
            }
            if (!eraseKeys.empty() && eraseKeys.back() == k) {
              continue;
            }
          }
        }
        scrubValue(node);
      }
      for (const auto& key : eraseKeys) {
        tbl.erase(key);
      }
    }

    void scrubValue(toml::node& node) {
      if (auto* tbl = node.as_table()) {
        scrubTable(*tbl);
      } else if (auto* arr = node.as_array()) {
        for (auto& item : *arr) {
          scrubValue(item);
        }
      }
    }

    template <typename Node>
    bool isNonEmptyNode(const Node& node) {
      if (const auto* s = node.as_string()) {
        return !s->get().empty();
      }
      if (const auto* arr = node.as_array()) {
        return !arr->empty();
      }
      return false;
    }

    template <typename Node>
    bool isExternalTemplateNode(const Node& node) {
      if (const auto* s = node.as_string()) {
        return isExternalPathString(s->get());
      }
      if (const auto* arr = node.as_array()) {
        return std::ranges::any_of(*arr, [](const toml::node& item) {
          const auto* str = item.as_string();
          return str != nullptr && isExternalPathString(str->get());
        });
      }
      return false;
    }

  } // namespace

  bool isValidProfileSlug(std::string_view slug) {
    if (slug.empty() || slug.size() > kMaxProfileSlugLength) {
      return false;
    }
    const auto isLower = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
    if (!(isLower(slug.front()) || isDigit(slug.front()))) {
      return false;
    }
    for (const char c : slug) {
      if (!(isLower(c) || isDigit(c) || c == '_' || c == '-')) {
        return false;
      }
    }
    return true;
  }

  ConfigPaths ConfigPaths::resolve() {
    return resolveFor(FileUtils::configDir(), FileUtils::stateDir());
  }

  ConfigPaths ConfigPaths::resolveFor(std::string_view configDirStr, std::string_view stateDirStr) {
    ConfigPaths p;
    p.configDir = std::filesystem::path(std::string(configDirStr));
    p.stateDir = std::filesystem::path(std::string(stateDirStr));
    p.configHome = p.configDir.parent_path();
    p.profileRoot = p.configDir / "profiles";
    p.hyprDir = p.configHome / "hypr";
    p.pointerPath = p.hyprDir / "active_profile.lua";

    std::error_code ec;
    const auto status = std::filesystem::symlink_status(p.pointerPath, ec);
    if (!ec && std::filesystem::exists(status)) {
      if (auto slug = readActiveProfile(p.pointerPath); slug.has_value()) {
        p.activeProfile = *slug;
      } else {
        p.activeProfile = "default";
        p.pointerValid = false;
      }
    }
    return p;
  }

  std::filesystem::path ConfigPaths::profileDir(std::string_view slug) const {
    return profileRoot / std::string(slug);
  }

  std::filesystem::path ConfigPaths::hyprProfileDir(std::string_view slug) const {
    return hyprDir / ("config." + std::string(slug));
  }

  std::filesystem::path ConfigPaths::overrideDirFor(std::string_view slug) const {
    return stateDir / "profiles" / std::string(slug);
  }

  std::filesystem::path ConfigPaths::overridesPathFor(std::string_view slug) const {
    return overrideDirFor(slug) / "settings.toml";
  }

  std::filesystem::path ConfigPaths::overridesPath() const { return overridesPathFor(activeProfile); }

  std::filesystem::path ConfigPaths::lastProfilePath() const { return stateDir / "last-profile"; }
  std::filesystem::path ConfigPaths::appliedProfilePath() const { return stateDir / "applied-profile"; }
  std::filesystem::path ConfigPaths::hyprStatusPath() const { return stateDir / "hypr-profile-status"; }
  std::filesystem::path ConfigPaths::lockPath() const { return stateDir / "profile.lock"; }
  std::filesystem::path ConfigPaths::auditLogPath() const { return stateDir / "profile-audit.log"; }

  ConfigLayerStack ConfigPaths::layerStack(std::span<const std::string> systemDirs) const {
    ConfigLayerStack stack;
    // systemConfigDirs() lists the most important first; merge least first.
    for (auto it = systemDirs.rbegin(); it != systemDirs.rend(); ++it) {
      ConfigLayer layer;
      layer.dir = std::filesystem::path(*it);
      layer.kind = ConfigLayerKind::System;
      layer.versioned = underSoftwareRoot(layer.dir);
      layer.label = "system";
      stack.layers.push_back(std::move(layer));
    }
    if (!configDir.empty()) {
      ConfigLayer machine;
      machine.dir = configDir;
      machine.kind = ConfigLayerKind::Machine;
      machine.versioned = underSoftwareRoot(configDir);
      machine.confineIncludes = machine.versioned;
      machine.includeRoot = configDir;
      machine.label = "machine";
      stack.layers.push_back(std::move(machine));
    }
    if (!profileRoot.empty() && isValidProfileSlug(activeProfile)) {
      ConfigLayer profile;
      profile.dir = profileDir(activeProfile);
      profile.kind = ConfigLayerKind::Profile;
      profile.versioned = underSoftwareRoot(profile.dir);
      profile.confineIncludes = profile.versioned;
      profile.includeRoot = profile.dir;
      profile.excludedFile = "profile.toml";
      profile.label = "profile";
      stack.layers.push_back(std::move(profile));
    }
    return stack;
  }

  void ConfigPaths::setActiveProfile(std::string_view slug) {
    if (isValidProfileSlug(slug)) {
      activeProfile = std::string(slug);
    }
  }

  std::optional<std::string> parseActiveProfilePointer(std::string_view content) {
    auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!content.empty() && isSpace(content.front())) {
      content.remove_prefix(1);
    }
    while (!content.empty() && isSpace(content.back())) {
      content.remove_suffix(1);
    }
    if (!content.starts_with("return")) {
      return std::nullopt;
    }
    content.remove_prefix(6);
    if (content.empty() || !isSpace(content.front())) {
      return std::nullopt;
    }
    while (!content.empty() && isSpace(content.front())) {
      content.remove_prefix(1);
    }
    if (content.size() < 3 || content.front() != '"' || content.back() != '"') {
      return std::nullopt;
    }
    content.remove_prefix(1);
    content.remove_suffix(1);
    if (content.find('"') != std::string_view::npos || content.find('\\') != std::string_view::npos
        || content.find('\n') != std::string_view::npos) {
      return std::nullopt;
    }
    std::string slug(content);
    if (!isValidProfileSlug(slug)) {
      return std::nullopt;
    }
    return slug;
  }

  std::optional<std::string> readActiveProfile(const std::filesystem::path& pointerPath) {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(pointerPath, ec);
    if (ec || !std::filesystem::exists(st)) {
      return std::nullopt;
    }
    if (std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
      return std::nullopt;
    }
    std::ifstream in(pointerPath, std::ios::binary);
    if (!in.is_open()) {
      return std::nullopt;
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (content.size() > 4096) {
      return std::nullopt;
    }
    return parseActiveProfilePointer(content);
  }

  bool ensurePrivateDir(const std::filesystem::path& dir, std::string* error) {
    if (dir.empty()) {
      return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
      if (error != nullptr) {
        *error = "failed to create " + dir.string() + ": " + ec.message();
      }
      return false;
    }
    std::filesystem::permissions(
        dir, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec
    );
    if (ec) {
      if (error != nullptr) {
        *error = "failed to set permissions on " + dir.string() + ": " + ec.message();
      }
      return false;
    }
    return true;
  }

  bool writeSecureFile(
      const std::filesystem::path& path, std::string_view content, unsigned mode, std::string* error,
      bool rejectSymlink, bool createParents
  ) {
    if (path.empty()) {
      if (error != nullptr) {
        *error = "empty path";
      }
      return false;
    }
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(path, ec);
    if (!ec && std::filesystem::exists(st)) {
      if (std::filesystem::is_symlink(st) && rejectSymlink) {
        if (error != nullptr) {
          *error = "refusing to write through symlink: " + path.string();
        }
        return false;
      }
    }
    const auto parent = path.parent_path();
    if (createParents && !parent.empty()) {
      if (!ensurePrivateDir(parent, error)) {
        return false;
      }
    }
    const auto tmpName =
        path.filename().string() + ".tmp." + std::to_string(::getpid()) + "."
        + std::to_string(++gTempCounter);
    const auto tmpPath = parent.empty() ? std::filesystem::path(tmpName) : parent / tmpName;
    const int fd = ::open(
        tmpPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, static_cast<mode_t>(mode & 0777)
    );
    if (fd < 0) {
      if (error != nullptr) {
        *error = errnoMessage("failed to create temp file");
      }
      return false;
    }
    if (::fchmod(fd, static_cast<mode_t>(mode & 0777)) != 0 || !writeAllFd(fd, content)) {
      if (error != nullptr) {
        *error = errnoMessage("failed to write temp file");
      }
      ::close(fd);
      ::unlink(tmpPath.c_str());
      return false;
    }
    (void)::fsync(fd);
    if (::close(fd) != 0) {
      if (error != nullptr) {
        *error = errnoMessage("failed to close temp file");
      }
      ::unlink(tmpPath.c_str());
      return false;
    }
    if (::rename(tmpPath.c_str(), path.c_str()) != 0) {
      if (error != nullptr) {
        *error = errnoMessage("failed to rename temp file");
      }
      ::unlink(tmpPath.c_str());
      return false;
    }
    return true;
  }

  bool writeActiveProfile(const ConfigPaths& paths, std::string_view slug, std::string* error) {
    if (!isValidProfileSlug(slug)) {
      if (error != nullptr) {
        *error = "invalid profile slug";
      }
      return false;
    }
    const std::string content = "return \"" + std::string(slug) + "\"\n";
    return writeSecureFile(paths.pointerPath, content, 0600, error, /*rejectSymlink=*/true);
  }

  std::optional<std::string> readStateString(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
      return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
      return std::nullopt;
    }
    std::string value((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ')) {
      value.pop_back();
    }
    return value;
  }

  bool writeStateString(const std::filesystem::path& path, std::string_view value, std::string* error) {
    return writeSecureFile(path, std::string(value) + "\n", 0600, error);
  }

  ProfileLock::~ProfileLock() { release(); }

  ProfileLock::ProfileLock(ProfileLock&& other) noexcept : m_fd(other.m_fd) { other.m_fd = -1; }

  ProfileLock& ProfileLock::operator=(ProfileLock&& other) noexcept {
    if (this != &other) {
      release();
      m_fd = other.m_fd;
      other.m_fd = -1;
    }
    return *this;
  }

  void ProfileLock::release() {
    if (m_fd >= 0) {
      ::flock(m_fd, LOCK_UN);
      ::close(m_fd);
      m_fd = -1;
    }
  }

  std::optional<ProfileLock> acquireProfileLock(
      const std::filesystem::path& lockPath, std::chrono::milliseconds timeout, std::string* error
  ) {
    if (lockPath.empty()) {
      if (error != nullptr) {
        *error = "empty profile lock path";
      }
      return std::nullopt;
    }
    if (!ensurePrivateDir(lockPath.parent_path(), error)) {
      return std::nullopt;
    }
    const int fd = ::open(lockPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
      if (error != nullptr) {
        *error = errnoMessage("failed to open profile lock");
      }
      return std::nullopt;
    }
    (void)::fchmod(fd, 0600);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
      if (::flock(fd, LOCK_EX | LOCK_NB) == 0) {
        return ProfileLock(fd);
      }
      if (errno == EINTR) {
        continue;
      }
      if (errno != EWOULDBLOCK && errno != EAGAIN) {
        if (error != nullptr) {
          *error = errnoMessage("failed to acquire profile lock");
        }
        ::close(fd);
        return std::nullopt;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        if (error != nullptr) {
          *error = "profile lock is busy (timed out after "
              + std::to_string(timeout.count()) + "ms); another profile operation is running, retry shortly";
        }
        ::close(fd);
        return std::nullopt;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
  }

  bool appendProfileAudit(const ConfigPaths& paths, std::string_view line) {
    if (paths.stateDir.empty()) {
      return false;
    }
    if (!ensurePrivateDir(paths.stateDir, nullptr)) {
      return false;
    }
    const auto logPath = paths.auditLogPath();
    std::error_code ec;
    const auto size = std::filesystem::file_size(logPath, ec);
    if (!ec && size > 1024 * 1024) {
      const auto rotated = logPath.string() + ".1";
      std::filesystem::remove(rotated, ec);
      std::filesystem::rename(logPath, rotated, ec);
    }
    const int fd = ::open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) {
      return false;
    }
    (void)::fchmod(fd, 0600);
    std::string record(line);
    if (record.empty() || record.back() != '\n') {
      record.push_back('\n');
    }
    const bool ok = writeAllFd(fd, record);
    ::close(fd);
    return ok;
  }

  std::string profileAuditLine(
      std::string_view from, std::string_view to, std::string_view result, std::string_view detail
  ) {
    std::string out = utcNow();
    out += " from=" + std::string(from);
    out += " to=" + std::string(to);
    out += " result=" + std::string(result);
    if (!detail.empty()) {
      out += " detail=" + std::string(detail);
    }
    return out;
  }

  void migrateLegacyProfileState(const ConfigPaths& paths, std::string* error) {
    if (paths.configDir.empty() || paths.stateDir.empty()) {
      return;
    }
    std::error_code ec;
    std::filesystem::create_directories(paths.stateDir, ec);
    std::filesystem::permissions(
        paths.stateDir, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec
    );
    if (!ensurePrivateDir(paths.stateDir / "profiles", error)) {
      return;
    }
    if (!ensurePrivateDir(paths.overrideDirFor("default"), error)) {
      return;
    }
    std::filesystem::create_directories(paths.profileRoot / "default", ec);

    const auto defaultConfig = paths.profileDir("default") / "config.toml";
    if (!std::filesystem::exists(defaultConfig, ec)) {
      (void)writeSecureFile(defaultConfig, "# Default Noctalia profile config.\n", 0644, nullptr, true, true);
    }

    const auto legacySettings = paths.stateDir / "settings.toml";
    const auto defaultOverrides = paths.overridesPathFor("default");
    const auto legacyStatus = std::filesystem::symlink_status(legacySettings, ec);
    const bool legacyExists = !ec && std::filesystem::exists(legacyStatus);
    const bool legacyIsSymlink = !ec && std::filesystem::is_symlink(legacyStatus);
    if (legacyExists && !legacyIsSymlink && !std::filesystem::exists(defaultOverrides, ec)) {
      std::ifstream in(legacySettings, std::ios::binary);
      if (in.is_open()) {
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        // Copy the legacy overrides into the default profile and leave the legacy
        // file untouched for older readers and rollback.
        (void)writeSecureFile(defaultOverrides, content, 0600, error);
      }
    }

    if (!std::filesystem::exists(paths.pointerPath, ec)) {
      std::error_code pEc;
      std::filesystem::create_directories(paths.hyprDir, pEc);
      (void)writeActiveProfile(paths, "default", nullptr);
    }
    const auto last = paths.lastProfilePath();
    if (!std::filesystem::exists(last, ec)) {
      (void)writeStateString(last, "default", nullptr);
    }
    const auto applied = paths.appliedProfilePath();
    if (!std::filesystem::exists(applied, ec)) {
      (void)writeStateString(applied, "default", nullptr);
    }
  }

  void validateVersionedTable(const toml::table& tbl, const std::filesystem::path& file, schema::Diagnostics& diag) {
    const std::string fileStr = file.string();
    if (const auto* hooks = tbl["hooks"].as_table()) {
      for (const auto& [kind, node] : *hooks) {
        if (isNonEmptyNode(node)) {
          diag.error(
              std::string("hooks.") + std::string(kind.str()),
              "hooks are not allowed in versioned profile layers", "config.versioned.hooks"
          );
        }
      }
    }
    const auto* theme = tbl["theme"].as_table();
    const auto* templates = theme != nullptr ? (*theme)["templates"].as_table() : nullptr;
    if (templates != nullptr) {
      if (auto v = (*templates)["enable_community_templates"].value<bool>(); v.has_value() && *v) {
        diag.error(
            "theme.templates.enable_community_templates",
            "community templates are not allowed in versioned profile layers", "config.versioned.community"
        );
      }
      if (const auto* ids = (*templates)["community_ids"].as_array(); ids != nullptr && !ids->empty()) {
        diag.error(
            "theme.templates.community_ids", "community templates are not allowed in versioned profile layers",
            "config.versioned.community"
        );
      }
      if (const auto* users = (*templates)["user"].as_table()) {
        for (const auto& [name, node] : *users) {
          const auto* ut = node.as_table();
          if (ut == nullptr) {
            continue;
          }
          const std::string base = "theme.templates.user." + std::string(name.str());
          for (const char* key : {"pre_hook", "post_hook", "post_action"}) {
            if (isNonEmptyNode((*ut)[key])) {
              diag.error(
                  base + "." + key, "template hooks are not allowed in versioned profile layers",
                  "config.versioned.template-hook"
              );
            }
          }
          for (const char* key : {"input_path", "output_path", "output_path_dynamic"}) {
            if (isExternalTemplateNode((*ut)[key])) {
              diag.error(
                  base + "." + key, "external template paths are not allowed in versioned profile layers",
                  "config.versioned.template-path"
              );
            }
          }
          if (const auto* modes = (*ut)["input_path_modes"].as_table()) {
            for (const char* key : {"dark", "light"}) {
              if (isExternalTemplateNode((*modes)[key])) {
                diag.error(
                    base + ".input_path_modes." + key,
                    "external template paths are not allowed in versioned profile layers",
                    "config.versioned.template-path"
                );
              }
            }
          }
        }
      }
    }
    (void)fileStr;
  }

  schema::Diagnostics validateVersionedLayers(const ConfigLayerStack& stack) {
    schema::Diagnostics diag;
    for (const auto& layer : stack.layers) {
      if (!layer.versioned || layer.dir.empty()) {
        continue;
      }
      std::error_code ec;
      if (!std::filesystem::is_directory(layer.dir, ec) || ec) {
        continue;
      }
      std::vector<std::filesystem::path> files;
      for (const auto& entry : std::filesystem::directory_iterator(layer.dir, ec)) {
        if (ec) {
          break;
        }
        if (!entry.is_regular_file() || entry.path().extension() != ".toml") {
          continue;
        }
        if (!layer.excludedFile.empty() && entry.path().filename() == layer.excludedFile) {
          continue;
        }
        files.push_back(entry.path());
      }
      std::ranges::sort(files);
      for (const auto& file : files) {
        try {
          const toml::table tbl = toml::parse_file(file.string());
          validateVersionedTable(tbl, file, diag);
        } catch (const toml::parse_error& e) {
          diag.fatalAt(parseErrorOrigin(e, file), "syntax", std::string(e.description()), "config.syntax");
        }
      }
    }
    return diag;
  }

  void sanitizeCapturedConfigTable(toml::table& tbl) {
    applyCredentialExportMode(tbl, CredentialExportMode::Omit);
    tbl.erase("hooks");
    if (auto* theme = tbl["theme"].as_table()) {
      if (auto* templates = (*theme)["templates"].as_table()) {
        templates->insert_or_assign("enable_community_templates", false);
        if (auto* ids = (*templates)["community_ids"].as_array()) {
          ids->clear();
        }
      }
    }
    scrubTable(tbl);
  }

  std::optional<std::string> captureExternalIncludeError(const ConfigLayerStack& stack) {
    for (const auto& layer : stack.layers) {
      if (layer.dir.empty()) {
        continue;
      }
      std::error_code ec;
      if (!std::filesystem::is_directory(layer.dir, ec) || ec) {
        continue;
      }
      for (const auto& entry : std::filesystem::directory_iterator(layer.dir, ec)) {
        if (ec) {
          break;
        }
        if (!entry.is_regular_file() || entry.path().extension() != ".toml") {
          continue;
        }
        if (!layer.excludedFile.empty() && entry.path().filename() == layer.excludedFile) {
          continue;
        }
        toml::table tbl;
        try {
          tbl = toml::parse_file(entry.path().string());
        } catch (const toml::parse_error&) {
          continue;
        }
        const auto* inc = tbl["include"].as_table();
        const auto* arr = inc != nullptr ? (*inc)["files"].as_array() : nullptr;
        if (arr == nullptr) {
          continue;
        }
        for (const auto& node : *arr) {
          const auto* s = node.as_string();
          if (s == nullptr) {
            continue;
          }
          const std::string raw = s->get();
          if (raw.empty()) {
            continue;
          }
          const std::filesystem::path p{raw};
          if (p.is_absolute() || raw.front() == '~' || raw.front() == '$') {
            return "capture refused: external include '" + raw + "' in " + entry.path().string();
          }
          if (!isPathUnder(layer.dir, entry.path().parent_path() / p)) {
            return "capture refused: escaping include '" + raw + "' in " + entry.path().string();
          }
        }
      }
    }
    return std::nullopt;
  }

} // namespace noctalia::config
