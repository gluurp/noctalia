#include "ui/style.h"

#include "render/core/render_styles.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

namespace {

  float g_cornerRadiusScale = 1.0F;
  bool g_buttonBordersEnabled = true;
  bool g_inputBordersEnabled = true;
  bool g_popupBordersEnabled = true;
  bool g_rtl = false;
  bool g_popupShadowsEnabled = true;
  bool g_cardBordersEnabled = true;
  bool g_closeButtonsEnabled = true;

} // namespace

namespace Style {

  namespace {
    thread_local CornerScaleSourcePtr t_activeSource;

    std::unordered_map<std::string, CornerScaleSourcePtr>& sources() {
      static std::unordered_map<std::string, CornerScaleSourcePtr> map;
      return map;
    }
  } // namespace

  float effectiveCornerScale(const CornerScaleSource* source) noexcept {
    if (source != nullptr && source->override.has_value()) {
      return std::clamp(*source->override, 0.0F, 2.0F);
    }
    return g_cornerRadiusScale;
  }

  float cornerRadiusScale() noexcept { return effectiveCornerScale(t_activeSource.get()); }

  CornerScaleSourcePtr activeCornerScaleSource() noexcept { return t_activeSource; }

  ScopedCornerScale::ScopedCornerScale(CornerScaleSourcePtr source) noexcept : m_previous(std::move(t_activeSource)) {
    t_activeSource = std::move(source);
  }

  ScopedCornerScale::~ScopedCornerScale() { t_activeSource = std::move(m_previous); }

  CornerScaleSourcePtr cornerScaleSource(std::string_view surface) {
    auto& map = sources();
    auto it = map.find(std::string(surface));
    if (it == map.end()) {
      it = map.emplace(std::string(surface), std::make_shared<CornerScaleSource>()).first;
    }
    return it->second;
  }

  void setCornerScaleOverride(std::string_view surface, std::optional<float> scale) {
    const auto source = cornerScaleSource(surface);
    if (scale.has_value()) {
      scale = std::clamp(*scale, 0.0F, 2.0F);
    }
    if (source->override == scale) {
      return;
    }
    source->override = scale;
    source->changed.emit();
    cornerRadiusChanged().emit();
  }

  void setCornerRadiusScale(float scale) {
    const float clamped = std::clamp(scale, 0.0F, 2.0F);
    if (g_cornerRadiusScale == clamped) {
      return;
    }
    g_cornerRadiusScale = clamped;
    cornerRadiusChanged().emit();
  }

  Signal<>& cornerRadiusChanged() {
    static Signal<> signal;
    return signal;
  }

  bool buttonBordersEnabled() noexcept { return g_buttonBordersEnabled; }

  void setButtonBordersEnabled(bool enabled) {
    if (g_buttonBordersEnabled == enabled) {
      return;
    }
    g_buttonBordersEnabled = enabled;
    buttonBordersChanged().emit();
  }

  Signal<>& buttonBordersChanged() {
    static Signal<> signal;
    return signal;
  }

  bool inputBordersEnabled() noexcept { return g_inputBordersEnabled; }

  void setInputBordersEnabled(bool enabled) {
    if (g_inputBordersEnabled == enabled) {
      return;
    }
    g_inputBordersEnabled = enabled;
    inputBordersChanged().emit();
  }

  Signal<>& inputBordersChanged() {
    static Signal<> signal;
    return signal;
  }

  bool popupBordersEnabled() noexcept { return g_popupBordersEnabled; }
  void setPopupBordersEnabled(bool enabled) { g_popupBordersEnabled = enabled; }

  bool rtl() noexcept { return g_rtl; }
  void setRtl(bool rtl) noexcept { g_rtl = rtl; }
  bool cardBordersEnabled() noexcept { return g_cardBordersEnabled; }
  void setCardBordersEnabled(bool enabled) { g_cardBordersEnabled = enabled; }

  bool popupShadowsEnabled() noexcept { return g_popupShadowsEnabled; }
  void setPopupShadowsEnabled(bool enabled) { g_popupShadowsEnabled = enabled; }

  bool closeButtonsEnabled() noexcept { return g_closeButtonsEnabled; }

  void setCloseButtonsEnabled(bool enabled) {
    if (g_closeButtonsEnabled == enabled) {
      return;
    }
    g_closeButtonsEnabled = enabled;
    closeButtonsChanged().emit();
  }

  Signal<>& closeButtonsChanged() {
    static Signal<> signal;
    return signal;
  }

  float scaledRadius(float radius, float localScale) noexcept { return radius * localScale * cornerRadiusScale(); }

  float scaledRadiusWith(float radius, float localScale, float cornerScale) noexcept {
    return radius * localScale * std::clamp(cornerScale, 0.0F, 2.0F);
  }

  Radii scaledRadii(const Radii& radii, float localScale) noexcept {
    return Radii{
        scaledRadius(radii.tl, localScale),
        scaledRadius(radii.tr, localScale),
        scaledRadius(radii.br, localScale),
        scaledRadius(radii.bl, localScale),
    };
  }

  float scaledRadiusSm(float localScale) noexcept { return scaledRadius(radiusSm, localScale); }

  float scaledRadiusMd(float localScale) noexcept { return scaledRadius(radiusMd, localScale); }

  float scaledRadiusLg(float localScale) noexcept { return scaledRadius(radiusLg, localScale); }

  float scaledRadiusXl(float localScale) noexcept { return scaledRadius(radiusXl, localScale); }

} // namespace Style
