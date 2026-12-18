#pragma once

#include "config/schema/diagnostics.h"
#include "config/toml.h"

#include <chrono>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace noctalia::config {

  constexpr std::size_t kMaxProfileSlugLength = 64;

  // Profile slugs are lowercase ASCII letters/digits followed by letters, digits,
  // '_' or '-'. Never a path.
  [[nodiscard]] bool isValidProfileSlug(std::string_view slug);

  enum class ConfigLayerKind { System, Machine, Profile, Override };

  struct ConfigLayer {
    std::filesystem::path dir;
    ConfigLayerKind kind = ConfigLayerKind::System;
    // True for layers whose source tree is versioned under ~/software.
    bool versioned = false;
    bool confineIncludes = false;
    std::filesystem::path includeRoot;
    std::filesystem::path excludedFile;
    std::string label;
  };

  struct ConfigLayerStack {
    std::vector<ConfigLayer> layers;
  };

  // Single source of truth for every config/profile path. All path building in
  // ConfigService, overrides, validation, CLI and watchers goes through this.
  struct ConfigPaths {
    std::filesystem::path configDir;   // <configHome>/noctalia
    std::filesystem::path stateDir;    // <stateHome>/noctalia
    std::filesystem::path configHome;  // base holding noctalia/ and hypr/
    std::filesystem::path profileRoot; // <configDir>/profiles (normative)
    std::filesystem::path hyprDir;
    std::filesystem::path pointerPath;
    std::string activeProfile = "default";
    // False when an existing pointer was invalid and the default was substituted.
    bool pointerValid = true;

    static ConfigPaths resolve();
    static ConfigPaths resolveFor(std::string_view configDir, std::string_view stateDir);

    [[nodiscard]] std::filesystem::path profileDir(std::string_view slug) const;
    [[nodiscard]] std::filesystem::path hyprProfileDir(std::string_view slug) const;
    [[nodiscard]] std::filesystem::path overrideDirFor(std::string_view slug) const;
    [[nodiscard]] std::filesystem::path overridesPathFor(std::string_view slug) const;
    [[nodiscard]] std::filesystem::path overridesPath() const;

    [[nodiscard]] std::filesystem::path lastProfilePath() const;
    [[nodiscard]] std::filesystem::path appliedProfilePath() const;
    [[nodiscard]] std::filesystem::path hyprStatusPath() const;
    [[nodiscard]] std::filesystem::path lockPath() const;
    [[nodiscard]] std::filesystem::path auditLogPath() const;

    // Lowest to highest: system dirs (least important first), machine layer,
    // active profile layer. The override file is overlaid separately.
    [[nodiscard]] ConfigLayerStack layerStack(std::span<const std::string> systemDirs) const;

    void setActiveProfile(std::string_view slug);
  };

  // Parses exactly `return "<slug>"` (optional surrounding whitespace / trailing
  // newline) from an active pointer file. Rejects extra statements.
  [[nodiscard]] std::optional<std::string> parseActiveProfilePointer(std::string_view content);
  [[nodiscard]] std::optional<std::string> readActiveProfile(const std::filesystem::path& pointerPath);

  // Atomic 0600 write in the pointer's directory (O_EXCL temp + rename). Refuses a
  // symlink at the pointer path.
  [[nodiscard]] bool writeActiveProfile(const ConfigPaths& paths, std::string_view slug, std::string* error = nullptr);

  // Atomic secure file write: parent dirs 0700, temp O_EXCL in same dir, explicit
  // mode, rename. Refuses symlink targets when rejectSymlink is set.
  [[nodiscard]] bool writeSecureFile(
      const std::filesystem::path& path, std::string_view content, unsigned mode,
      std::string* error = nullptr, bool rejectSymlink = true, bool createParents = true
  );
  [[nodiscard]] bool ensurePrivateDir(const std::filesystem::path& dir, std::string* error = nullptr);

  [[nodiscard]] std::optional<std::string> readStateString(const std::filesystem::path& path);
  [[nodiscard]] bool writeStateString(const std::filesystem::path& path, std::string_view value, std::string* error = nullptr);

  // Cross-process flock on profile.lock with a bounded wait (default 5s).
  class ProfileLock {
  public:
    ProfileLock() = default;
    ~ProfileLock();
    ProfileLock(const ProfileLock&) = delete;
    ProfileLock& operator=(const ProfileLock&) = delete;
    ProfileLock(ProfileLock&& other) noexcept;
    ProfileLock& operator=(ProfileLock&& other) noexcept;
    [[nodiscard]] bool valid() const noexcept { return m_fd >= 0; }
    int fd() const noexcept { return m_fd; }
    void release();

  private:
    friend std::optional<ProfileLock>
    acquireProfileLock(const std::filesystem::path&, std::chrono::milliseconds, std::string*);
    explicit ProfileLock(int fd) : m_fd(fd) {}
    int m_fd = -1;
  };

  [[nodiscard]] std::optional<ProfileLock> acquireProfileLock(
      const std::filesystem::path& lockPath, std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
      std::string* error = nullptr
  );

  // One line appended to profile-audit.log (0600, rotate at 1 MiB to .log.1).
  [[nodiscard]] bool appendProfileAudit(const ConfigPaths& paths, std::string_view line);
  [[nodiscard]] std::string profileAuditLine(
      std::string_view from, std::string_view to, std::string_view result, std::string_view detail = {}
  );

  // First-run migration: copy legacy state/settings.toml to the per-profile
  // default override (leaving the legacy file untouched), seed an empty
  // profiles/default/config.toml, and pointer/last-profile/applied-profile.
  void migrateLegacyProfileState(const ConfigPaths& paths, std::string* error = nullptr);

  // Security validation for versioned (~/software) layers: rejects hooks, template
  // hooks, community templates and external template paths.
  [[nodiscard]] schema::Diagnostics validateVersionedLayers(const ConfigLayerStack& stack);
  void validateVersionedTable(const toml::table& tbl, const std::filesystem::path& file, schema::Diagnostics& diag);

  // Capture sanitizer: removes credential markers, hooks, template hook fields and
  // external template paths from a flattened config table.
  void sanitizeCapturedConfigTable(toml::table& tbl);
  // Returns an error when any layer file has an include that is external/escaping.
  [[nodiscard]] std::optional<std::string> captureExternalIncludeError(const ConfigLayerStack& stack);

} // namespace noctalia::config
