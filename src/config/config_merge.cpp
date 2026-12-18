#include "config/config_merge.h"

#include "config/config_service.h"
#include "core/application_identity.h"
#include "core/log.h"
#include "util/file_utils.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <ranges>
#include <set>
#include <system_error>
#include <utility>

namespace noctalia::config {

  namespace {

    constexpr Logger kLog("config");

    std::vector<std::filesystem::path> sortedTomlInDir(const std::filesystem::path& dir, const std::string& excluded) {
      std::vector<std::filesystem::path> files;
      std::error_code ec;
      if (!std::filesystem::is_directory(dir, ec) || ec) {
        return files;
      }
      for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".toml") {
          continue;
        }
        if (!excluded.empty() && entry.path().filename() == excluded) {
          continue;
        }
        files.push_back(entry.path());
      }
      std::ranges::sort(files);
      return files;
    }

    std::filesystem::path canonicalKey(const std::filesystem::path& path) {
      std::error_code ec;
      auto key = std::filesystem::weakly_canonical(path, ec);
      return ec ? path.lexically_normal() : key;
    }

    bool isUnderRoot(const std::filesystem::path& root, const std::filesystem::path& candidate) {
      const auto canonRoot = canonicalKey(root);
      const auto canonCand = canonicalKey(candidate);
      auto rIt = canonRoot.begin();
      auto cIt = canonCand.begin();
      for (; rIt != canonRoot.end(); ++rIt, ++cIt) {
        if (cIt == canonCand.end() || *rIt != *cIt) {
          return false;
        }
      }
      return true;
    }

    struct IncludeEntry {
      std::string value;
      schema::SourceOrigin origin;
    };

    struct IncludeDirective {
      std::vector<IncludeEntry> files;
      bool autoload = true;
      bool hasAutoload = false;
    };

    struct LayerContext {
      const ConfigLayer* layer = nullptr;
      MergeResult* out = nullptr;
      std::set<std::filesystem::path> visited;
      std::filesystem::path skipCanonical;
    };

    IncludeDirective readInclude(const std::filesystem::path& path, const toml::table& tbl) {
      IncludeDirective directive;
      const auto* inc = tbl["include"].as_table();
      if (inc == nullptr) {
        return directive;
      }
      if (auto v = (*inc)["autoload"].value<bool>()) {
        directive.autoload = *v;
        directive.hasAutoload = true;
      }
      if (const auto* arr = (*inc)["files"].as_array()) {
        for (const auto& node : *arr) {
          if (auto s = node.value<std::string>()) {
            const auto& src = node.source();
            directive.files.push_back(
                IncludeEntry{std::move(*s), schema::SourceOrigin{path.string(), src.begin.line, src.begin.column}}
            );
          }
        }
      }
      return directive;
    }

    toml::table loadAndExpand(const std::filesystem::path& path, LayerContext& ctx);

    toml::table expandFile(const std::filesystem::path& path, const toml::table& parsed, LayerContext& ctx) {
      auto& out = *ctx.out;
      const auto key = canonicalKey(path);
      if (ctx.visited.contains(key)) {
        kLog.warn("config include cycle or duplicate skipped: {}", key.string());
        return toml::table{};
      }
      ctx.visited.insert(key);
      out.loadedFiles.push_back(key);

      const std::string includingDir = path.parent_path().string();
      const IncludeDirective directive = readInclude(path, parsed);

      toml::table base;
      for (const auto& entry : directive.files) {
        const std::string expanded = FileUtils::expandEnvVars(entry.value);
        const std::filesystem::path target = FileUtils::resolvePath(expanded, includingDir);

        if (ctx.layer != nullptr && ctx.layer->confineIncludes) {
          if (!isUnderRoot(ctx.layer->includeRoot, target)) {
            if (out.firstError.empty()) {
              out.firstError = "include escapes layer root: " + entry.value;
              out.firstErrorOrigin = entry.origin;
            }
            kLog.warn(
                "config include escapes layer root: {} (from {}, root {})", target.string(), path.string(),
                ctx.layer->includeRoot.string()
            );
            continue;
          }
        }

        std::error_code ec;
        if (std::filesystem::is_directory(target, ec) && !ec) {
          out.watchedDirs.push_back(canonicalKey(target));
          for (const auto& child : sortedTomlInDir(target, {})) {
            ConfigService::deepMerge(base, loadAndExpand(child, ctx));
          }
        } else if (std::filesystem::is_regular_file(target, ec) && !ec) {
          ConfigService::deepMerge(base, loadAndExpand(target, ctx));
        } else {
          if (out.firstError.empty()) {
            out.firstError = std::format("include not found: {}", entry.value);
            out.firstErrorOrigin = entry.origin;
          }
          kLog.warn("config include not found: {} (from {})", target.string(), path.string());
        }
      }

      const std::string layerLabel = ctx.layer != nullptr ? ctx.layer->label : std::string{};
      out.origins.record(path, parsed, layerLabel);

      toml::table body = parsed;
      body.erase("include");
      ConfigService::deepMerge(base, body);
      return base;
    }

    toml::table loadAndExpand(const std::filesystem::path& path, LayerContext& ctx) {
      toml::table parsed;
      try {
        parsed = toml::parse_file(path.string());
      } catch (const toml::parse_error& e) {
        if (ctx.out->firstError.empty()) {
          ctx.out->firstError = std::string(e.description());
          ctx.out->firstErrorOrigin = parseErrorOrigin(e, path);
        }
        kLog.warn("parse error in {}: {}", path.string(), e.description());
        return toml::table{};
      }
      return expandFile(path, parsed, ctx);
    }

    toml::table mergeLayerDir(const ConfigLayer& layer, const std::filesystem::path& userDir, const std::filesystem::path& skipCanonical, MergeResult& out) {
      struct Root {
        std::filesystem::path path;
        toml::table table;
        bool optOut = false;
      };
      std::vector<Root> roots;
      bool anyOptOut = false;
      const std::string excluded = layer.excludedFile.empty() ? std::string{} : layer.excludedFile.string();
      const auto dir = layer.dir;
      std::error_code dirEc;
      if (dir.empty() || !std::filesystem::is_directory(dir, dirEc) || dirEc) {
        return {};
      }
      if (layer.kind == ConfigLayerKind::System && !userDir.empty() && canonicalKey(dir) == userDir) {
        return {};
      }
      out.watchedDirs.push_back(canonicalKey(dir));

      for (const auto& path : sortedTomlInDir(dir, excluded)) {
        if (!skipCanonical.empty() && canonicalKey(path) == skipCanonical) {
          continue;
        }
        toml::table tbl;
        try {
          tbl = toml::parse_file(path.string());
        } catch (const toml::parse_error& e) {
          if (out.firstError.empty()) {
            out.firstError = std::string(e.description());
            out.firstErrorOrigin = parseErrorOrigin(e, path);
          }
          kLog.warn("parse error in {}: {}", path.string(), e.description());
          continue;
        }
        const IncludeDirective directive = readInclude(path, tbl);
        const bool optOut = directive.hasAutoload && !directive.autoload;
        anyOptOut = anyOptOut || optOut;
        roots.push_back(Root{.path = path, .table = std::move(tbl), .optOut = optOut});
      }

      LayerContext ctx;
      ctx.layer = &layer;
      ctx.out = &out;
      ctx.skipCanonical = skipCanonical;
      toml::table merged;
      for (const auto& root : roots) {
        if (anyOptOut && !root.optOut) {
          continue;
        }
        ConfigService::deepMerge(merged, expandFile(root.path, root.table, ctx));
      }
      return merged;
    }

  } // namespace

  std::vector<std::string> systemConfigDirs() {
    const char* raw = std::getenv("XDG_CONFIG_DIRS");
    const std::string_view searchPath = (raw != nullptr && raw[0] != '\0') ? std::string_view(raw) : "/etc/xdg";
    const std::string& appName = applicationIdentity().name;

    std::vector<std::string> dirs;
    for (const auto base : searchPath | std::views::split(':')) {
      const std::string_view baseDir(base.begin(), base.end());
      if (!baseDir.starts_with('/')) {
        continue;
      }
      std::string dir = canonicalKey(std::filesystem::path(baseDir) / appName).string();
      if (!std::ranges::contains(dirs, dir)) {
        dirs.push_back(std::move(dir));
      }
    }
    return dirs;
  }

  MergeResult mergeConfigLayers(const ConfigLayerStack& stack, std::string_view skipFile) {
    MergeResult out;
    const std::filesystem::path skipCanonical =
        skipFile.empty() ? std::filesystem::path{} : canonicalKey(std::filesystem::path(std::string(skipFile)));
    std::filesystem::path userDir;
    for (const auto& layer : stack.layers) {
      if (layer.kind == ConfigLayerKind::Machine && !layer.dir.empty()) {
        userDir = canonicalKey(layer.dir);
      }
    }
    for (const auto& layer : stack.layers) {
      toml::table merged = mergeLayerDir(layer, userDir, skipCanonical, out);
      ConfigService::deepMerge(out.merged, merged);
    }
    return out;
  }

  MergeResult mergeConfigWithIncludes(
      std::string_view configDir, std::span<const std::string> systemConfigDirs, std::string_view skipFile
  ) {
    ConfigLayerStack stack;
    for (auto it = systemConfigDirs.rbegin(); it != systemConfigDirs.rend(); ++it) {
      ConfigLayer layer;
      layer.dir = std::filesystem::path(*it);
      layer.kind = ConfigLayerKind::System;
      layer.label = "system";
      stack.layers.push_back(std::move(layer));
    }
    if (!configDir.empty()) {
      ConfigLayer user;
      user.dir = std::filesystem::path(std::string(configDir));
      user.kind = ConfigLayerKind::Machine;
      user.label = "machine";
      stack.layers.push_back(std::move(user));
    }
    return mergeConfigLayers(stack, skipFile);
  }

} // namespace noctalia::config
