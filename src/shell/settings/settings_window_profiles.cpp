#include "app/profile_service.h"
#include "core/deferred_call.h"
#include "shell/settings/settings_window.h"

#include <string>
#include <utility>

void SettingsWindow::setProfileStatus(std::string message, bool error) {
  m_profileStatusMessage = std::move(message);
  m_profileStatusError = error;
  requestSceneRebuild();
}

void SettingsWindow::applyProfile(std::string name) {
  if (m_profileService == nullptr || m_profileSwitching) {
    return;
  }
  m_profileSwitching = true;
  m_profileSwitchingTo = name;
  m_profileStatusMessage.clear();
  m_profileStatusError = false;
  requestSceneRebuild();
  DeferredCall::callLater([this, name = std::move(name)] {
    m_profileSwitching = false;
    m_profileSwitchingTo.clear();
    if (m_profileService == nullptr) {
      m_profileStatusMessage = "Profile service unavailable";
      m_profileStatusError = true;
      requestSceneRebuild();
      return;
    }
    auto result = m_profileService->use(name, false);
    m_profileStatusMessage = result.ok ? result.message : result.error;
    m_profileStatusError = !result.ok;
    requestSceneRebuild();
  });
}

void SettingsWindow::createProfile(std::string name) {
  if (m_profileService == nullptr) {
    setProfileStatus("Profile service unavailable", true);
    return;
  }
  auto result = m_profileService->create(name, {}, m_profileCreateCapture);
  if (result.ok) {
    m_profileCreating = false;
    m_profileCreateCapture = false;
  }
  setProfileStatus(result.ok ? result.message : result.error, !result.ok);
}

void SettingsWindow::renameProfile(std::string oldName, std::string newName) {
  if (m_profileService == nullptr) {
    setProfileStatus("Profile service unavailable", true);
    return;
  }
  auto result = m_profileService->rename(oldName, newName);
  if (result.ok) {
    m_profileRenamingName.clear();
  }
  setProfileStatus(result.ok ? result.message : result.error, !result.ok);
}

void SettingsWindow::deleteProfile(std::string name) {
  if (m_profileService == nullptr) {
    setProfileStatus("Profile service unavailable", true);
    return;
  }
  auto result = m_profileService->remove(name);
  if (result.ok) {
    m_profilePendingDelete.clear();
  }
  setProfileStatus(result.ok ? result.message : result.error, !result.ok);
}

void SettingsWindow::rollbackProfile() {
  if (m_profileService == nullptr || m_profileSwitching) {
    return;
  }
  m_profileSwitching = true;
  m_profileStatusMessage.clear();
  m_profileStatusError = false;
  requestSceneRebuild();
  DeferredCall::callLater([this] {
    m_profileSwitching = false;
    m_profileSwitchingTo.clear();
    if (m_profileService == nullptr) {
      m_profileStatusMessage = "Profile service unavailable";
      m_profileStatusError = true;
      requestSceneRebuild();
      return;
    }
    auto result = m_profileService->rollback(false);
    m_profileStatusMessage = result.ok ? result.message : result.error;
    m_profileStatusError = !result.ok;
    requestSceneRebuild();
  });
}
