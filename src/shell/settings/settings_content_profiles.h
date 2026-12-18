#pragma once

#include "app/profile_service.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

class Flex;

namespace settings {

  // Data + actions for the Profiles settings section. Populated by SettingsWindow
  // from ProfileService; the section is fully custom (no registry entries).
  struct SettingsProfilesContext {
    float scale = 1.0F;
    std::string_view selectedSection;
    bool searchActive = false;
    std::vector<noctalia::profiles::ProfileInfo> profiles;
    std::string activeProfile;
    std::string statusMessage;
    bool statusError = false;
    bool switching = false;
    std::string switchingTo;
    std::string rollbackTarget;

    bool creating = false;
    bool createCapture = false;
    std::string renamingName;
    std::string pendingDelete;

    Flex* pageTitleRow = nullptr;

    std::function<void(const std::string&)> applyProfile;
    std::function<void(const std::string&)> createProfile;
    std::function<void(const std::string&, const std::string&)> renameProfile;
    std::function<void(const std::string&)> deleteProfile;
    std::function<void()> rollbackProfile;

    std::function<void()> beginCreate;
    std::function<void()> cancelCreate;
    std::function<void(bool)> setCreateCapture;
    std::function<void(const std::string&)> beginRename;
    std::function<void()> cancelRename;
    std::function<void(const std::string&)> requestDelete;
    std::function<void()> cancelDelete;
    std::function<void()> requestRebuild;
  };

  // Render the Profiles section into `content` when ctx.selectedSection == "profiles".
  void addSettingsProfiles(Flex& content, SettingsProfilesContext ctx);

} // namespace settings
