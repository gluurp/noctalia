#include "shell/settings/settings_content_profiles.h"

#include "i18n/i18n.h"
#include "shell/settings/settings_content_common.h"
#include "shell/settings/settings_registry.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace settings {

  namespace {
    std::unique_ptr<Label>
    makeLabel(std::string_view text, float fontSize, ColorRole role, FontWeight weight = FontWeight::Normal) {
      return ui::label({
          .text = std::string(text),
          .fontSize = fontSize,
          .fontWeight = weight,
          .color = colorSpecFromRole(role),
      });
    }

    std::unique_ptr<Button> makeActionButton(
        std::string text, ButtonVariant variant, float scale, std::function<void()> onClick, std::string glyph = {},
        bool enabled = true
    ) {
      ui::ButtonProps props;
      props.text = std::move(text);
      if (!glyph.empty()) {
        props.glyph = std::move(glyph);
        props.glyphSize = Style::fontSizeBody * scale;
      }
      props.fontSize = Style::fontSizeCaption * scale;
      props.variant = variant;
      props.enabled = enabled;
      props.minHeight = Style::controlHeightSm * scale;
      props.paddingV = Style::spaceXs * scale;
      props.paddingH = Style::spaceSm * scale;
      props.styleRadius = Style::radiusSm;
      props.styleRadiusScale = scale;
      props.onClick = std::move(onClick);
      return ui::button(std::move(props));
    }

    std::unique_ptr<Input> makeNameInput(
        std::string value, std::string placeholder, float scale, Input** out, std::function<void(const std::string&)> onSubmit
    ) {
      Input* inputPtr = nullptr;
      auto input = ui::input({
          .out = &inputPtr,
          .value = std::move(value),
          .placeholder = std::move(placeholder),
          .fontSize = Style::fontSizeBody * scale,
          .controlHeight = Style::controlHeight * scale,
          .horizontalPadding = Style::spaceSm * scale,
          .width = 260.0F * scale,
          .height = Style::controlHeight * scale,
      });
      if (inputPtr != nullptr) {
        inputPtr->setOnChange([inputPtr](const std::string&) { inputPtr->setInvalid(false); });
        inputPtr->setOnSubmit(std::move(onSubmit));
      }
      *out = inputPtr;
      return input;
    }
  } // namespace

  void addSettingsProfiles(Flex& content, SettingsProfilesContext ctx) {
    if (ctx.selectedSection != "profiles") {
      return;
    }
    const float scale = ctx.scale;

    auto sectionCol = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceLg * scale,
        .fill = clearColorSpec(),
        .fillWidth = true,
    });
    Flex* section = sectionCol.get();
    content.addChild(std::move(sectionCol));

    auto titleRow = ui::row(
        {.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .fillWidth = true},
        ui::glyph({
            .glyph = "user",
            .glyphSize = Style::fontSizeHeader * scale,
            .color = colorSpecFromRole(ColorRole::Primary),
        }),
        makeLabel(
            i18n::tr("settings.navigation.sections.profiles"), Style::fontSizeHeader * scale, ColorRole::Primary,
            FontWeight::Bold
        )
    );
    if (ctx.pageTitleRow != nullptr && !ctx.searchActive && ctx.pageTitleRow->children().empty()) {
      ctx.pageTitleRow->addChild(std::move(titleRow));
    } else {
      section->addChild(std::move(titleRow));
    }

    // ── Active profile + status / rollback banner ─────────────────────────
    Flex* activeBody = addSettingsCard(*section, i18n::tr("settings.profiles.active-title"), scale);
    const std::string activeName = ctx.activeProfile.empty() ? std::string("default") : ctx.activeProfile;
    activeBody->addChild(ui::row(
        {.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .fillWidth = true},
        makeLabel(activeName, Style::fontSizeTitle * scale, ColorRole::Primary, FontWeight::Bold),
        ui::spacer(),
        makeLabel(
            i18n::tr("settings.profiles.badge-active"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant,
            FontWeight::Medium
        )
    ));
    activeBody->addChild(makeLabel(
        i18n::tr("settings.profiles.active-desc"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant
    ));

    if (ctx.switching) {
      const std::string target = ctx.switchingTo.empty() ? activeName : ctx.switchingTo;
      activeBody->addChild(ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .fillWidth = true},
          ui::spinner({.spinnerSize = Style::fontSizeBody * scale, .spinning = true}),
          makeLabel(
              i18n::tr("settings.profiles.applying-to", "name", target), Style::fontSizeBody * scale,
              ColorRole::OnSurface, FontWeight::Medium
          )
      ));
    }

    if (!ctx.statusMessage.empty()) {
      const ColorRole fg = ctx.statusError ? ColorRole::OnErrorContainer : ColorRole::OnSecondaryContainer;
      auto banner = ui::column({
          .align = FlexAlign::Stretch,
          .gap = Style::spaceXs * scale,
          .padding = Style::spaceSm * scale,
          .configure = [scale, error = ctx.statusError](Flex& container) {
            container.setStyleRadius(Style::radiusSm, scale);
            container.setFill(colorSpecFromRole(error ? ColorRole::ErrorContainer : ColorRole::SecondaryContainer));
            container.setBorder(colorSpecFromRole(error ? ColorRole::Error : ColorRole::Secondary), Style::borderWidth);
          },
      });
      banner->addChild(makeLabel(ctx.statusMessage, Style::fontSizeCaption * scale, fg));
      activeBody->addChild(std::move(banner));
    }

    if (!ctx.rollbackTarget.empty() && !ctx.switching && ctx.rollbackProfile) {
      activeBody->addChild(ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .fillWidth = true},
          ui::spacer(),
          makeActionButton(
              i18n::tr("settings.profiles.rollback", "name", ctx.rollbackTarget), ButtonVariant::Default, scale,
              [cb = ctx.rollbackProfile] {
                if (cb) {
                  cb();
                }
              },
              "history"
          )
      ));
    }

    // ── Available profiles ────────────────────────────────────────────────
    Flex* listBody = addSettingsCard(*section, i18n::tr("settings.profiles.list-title"), scale);

    if (ctx.creating) {
      Input* createInput = nullptr;
      auto input = makeNameInput(
          {}, i18n::tr("settings.profiles.name-placeholder"), scale, &createInput,
          [cb = ctx.createProfile](const std::string& name) {
            if (cb) {
              cb(name);
            }
          }
      );
      auto createRow = ui::row({
          .align = FlexAlign::Center,
          .gap = Style::spaceSm * scale,
          .fillWidth = true,
      });
      createRow->addChild(std::move(input));
      createRow->addChild(makeActionButton(
          i18n::tr("settings.profiles.create"), ButtonVariant::Primary, scale,
          [cb = ctx.createProfile, createInput] {
            if (cb && createInput != nullptr) {
              cb(createInput->value());
            }
          },
          "add"
      ));
      createRow->addChild(makeActionButton(
          i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, scale,
          [cb = ctx.cancelCreate] {
            if (cb) {
              cb();
            }
          }
      ));
      listBody->addChild(std::move(createRow));
      listBody->addChild(makeLabel(
          i18n::tr("settings.profiles.duplicate-note"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant
      ));
      auto captureRow = ui::row({
          .align = FlexAlign::Center,
          .gap = Style::spaceSm * scale,
          .fillWidth = true,
      });
      auto captureText = ui::column({.align = FlexAlign::Start, .gap = 2.0F * scale, .flexGrow = 1.0F});
      captureText->addChild(makeLabel(
          i18n::tr("settings.profiles.capture"), Style::fontSizeBody * scale, ColorRole::OnSurface, FontWeight::Medium
      ));
      captureText->addChild(makeLabel(
          i18n::tr("settings.profiles.capture-desc"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant
      ));
      captureRow->addChild(std::move(captureText));
      captureRow->addChild(
          ui::toggle({
              .checked = ctx.createCapture,
              .scale = scale,
              .onChange = [cb = ctx.setCreateCapture](bool on) {
                if (cb) {
                  cb(on);
                }
              },
          })
      );
      listBody->addChild(std::move(captureRow));
    } else {
      auto newRow = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .fillWidth = true});
      newRow->addChild(ui::spacer());
      newRow->addChild(makeActionButton(
          i18n::tr("settings.profiles.new"), ButtonVariant::Primary, scale,
          [cb = ctx.beginCreate] {
            if (cb) {
              cb();
            }
          },
          "add"
      ));
      listBody->addChild(std::move(newRow));
    }

    if (ctx.profiles.empty()) {
      listBody->addChild(makeLabel(
          i18n::tr("settings.profiles.empty"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant
      ));
      return;
    }

    for (const auto& profile : ctx.profiles) {
      const bool isActive = profile.active || profile.name == activeName;
      const bool canDelete = !isActive && !profile.lastUsed && ctx.profiles.size() > 1;
      const bool isSwitchingTo = ctx.switching && ctx.switchingTo == profile.name;
      const bool isRenaming = ctx.renamingName == profile.name;

      auto row = ui::row({
          .align = FlexAlign::Center,
          .gap = Style::spaceSm * scale,
          .fillWidth = true,
      });
      auto info = ui::column({.align = FlexAlign::Start, .gap = 2.0F * scale, .flexGrow = 1.0F});
      auto nameRow = ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs * scale});
      nameRow->addChild(makeLabel(profile.name, Style::fontSizeBody * scale, ColorRole::OnSurface, FontWeight::Bold));
      if (isActive) {
        nameRow->addChild(makeLabel(
            i18n::tr("settings.profiles.badge-active"), Style::fontSizeCaption * scale, ColorRole::Primary,
            FontWeight::Medium
        ));
      }
      if (profile.lastUsed) {
        nameRow->addChild(makeLabel(
            i18n::tr("settings.profiles.badge-last"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant,
            FontWeight::Medium
        ));
      }
      info->addChild(std::move(nameRow));
      if (!profile.description.empty()) {
        info->addChild(
            makeLabel(profile.description, Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant)
        );
      }
      if (!profile.hasHypr) {
        info->addChild(makeLabel(
            i18n::tr("settings.profiles.missing-hypr"), Style::fontSizeCaption * scale, ColorRole::Error
        ));
      }
      row->addChild(std::move(info));

      if (isRenaming) {
        Input* renameInput = nullptr;
        auto input = makeNameInput(
            profile.name, i18n::tr("settings.profiles.name-placeholder"), scale, &renameInput,
            [cb = ctx.renameProfile, oldName = profile.name](const std::string& newName) {
              if (cb) {
                cb(oldName, newName);
              }
            }
        );
        row->addChild(std::move(input));
        row->addChild(makeActionButton(
            i18n::tr("settings.profiles.rename-save"), ButtonVariant::Primary, scale,
            [cb = ctx.renameProfile, oldName = profile.name, renameInput] {
              if (cb && renameInput != nullptr) {
                cb(oldName, renameInput->value());
              }
            }
        ));
        row->addChild(makeActionButton(
            i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, scale,
            [cb = ctx.cancelRename] {
              if (cb) {
                cb();
              }
            }
        ));
      } else if (isSwitchingTo) {
        row->addChild(
            ui::spinner({.spinnerSize = Style::controlHeightSm * scale * 0.7F, .spinning = true})
        );
        row->addChild(makeLabel(
            i18n::tr("settings.profiles.applying"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant
        ));
      } else {
        row->addChild(makeActionButton(
            i18n::tr("settings.profiles.apply"), isActive ? ButtonVariant::Ghost : ButtonVariant::Primary, scale,
            [cb = ctx.applyProfile, name = profile.name] {
              if (cb) {
                cb(name);
              }
            },
            "check",
            !isActive && !ctx.switching
        ));
        row->addChild(makeActionButton(
            i18n::tr("settings.profiles.rename"), ButtonVariant::Ghost, scale,
            [cb = ctx.beginRename, name = profile.name] {
              if (cb) {
                cb(name);
              }
            },
            {},
            !ctx.switching
        ));
        row->addChild(makeActionButton(
            i18n::tr("settings.profiles.delete"), ButtonVariant::Ghost, scale,
            [cb = ctx.requestDelete, name = profile.name] {
              if (cb) {
                cb(name);
              }
            },
            "trash",
            canDelete && !ctx.switching
        ));
      }
      listBody->addChild(std::move(row));

      if (ctx.pendingDelete == profile.name) {
        auto panel = ui::column({
            .align = FlexAlign::Stretch,
            .gap = Style::spaceXs * scale,
            .padding = Style::spaceSm * scale,
            .configure = [scale](Flex& p) {
              p.setStyleRadius(Style::radiusSm, scale);
              p.setFill(colorSpecFromRole(ColorRole::ErrorContainer));
              p.setBorder(colorSpecFromRole(ColorRole::Error), Style::borderWidth);
            },
        });
        panel->addChild(makeLabel(
            i18n::tr("settings.profiles.delete-confirm-title", "name", profile.name), Style::fontSizeBody * scale,
            ColorRole::OnErrorContainer, FontWeight::Bold
        ));
        panel->addChild(makeLabel(
            i18n::tr("settings.profiles.delete-confirm-desc"), Style::fontSizeCaption * scale,
            ColorRole::OnErrorContainer
        ));
        panel->addChild(ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceSm * scale},
            ui::spacer(),
            makeActionButton(
                i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, scale,
                [cb = ctx.cancelDelete] {
                  if (cb) {
                    cb();
                  }
                }
            ),
            makeActionButton(
                i18n::tr("settings.profiles.delete"), ButtonVariant::Destructive, scale,
                [cb = ctx.deleteProfile, name = profile.name] {
                  if (cb) {
                    cb(name);
                  }
                },
                "trash"
            )
        ));
        listBody->addChild(std::move(panel));
      }
    }

    listBody->addChild(makeLabel(
        i18n::tr("settings.profiles.delete-disabled-hint"), Style::fontSizeCaption * scale, ColorRole::OnSurfaceVariant
    ));
  }

} // namespace settings
