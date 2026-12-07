// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "menu_pages.h"

#include <string>
#include <utility>

namespace edi::menu {
namespace {

[[nodiscard]] std::string menu_title(IMessageService &messages, std::string_view locale)
{
    return key_or(messages, "menu.title", locale, "xxhh menu", "xxhh 菜单");
}

[[nodiscard]] FormButton button(std::string text, std::string_view action)
{
    return FormButton{truncate_text(std::move(text)), "", std::string(action), true};
}

[[nodiscard]] std::string page_label(int page, int pages, IMessageService &messages, std::string_view locale)
{
    (void)messages;
    (void)locale;
    return local_text(locale, "Page " + std::to_string(page) + "/" + std::to_string(pages),
                      "第 " + std::to_string(page) + "/" + std::to_string(pages) + " 页");
}

void append_navigation(FormModel &form, int page, int pages, IMessageService &messages, std::string_view locale)
{
    if (page > 1) {
        form.controls.emplace_back(
            button(key_or(messages, "menu.button.prev", locale, "Previous", "上一页"), kActionPrev));
    }
    if (page < pages) {
        form.controls.emplace_back(
            button(key_or(messages, "menu.button.next", locale, "Next", "下一页"), kActionNext));
    }
    form.controls.emplace_back(button(local_text(locale, "Main menu", "返回主菜单"), kActionReturnHub));
    form.controls.emplace_back(button(key_or(messages, "menu.button.close", locale, "Close", "关闭"), kActionClose));
}

}  // namespace

FormModel MenuPages::build_hub(const HubPageSpec &spec, IMessageService &messages, std::string_view locale)
{
    FormModel form;
    form.kind = FormKind::action;
    form.title = menu_title(messages, locale);
    if (spec.page > 1) {
        form.content = local_text(locale, "Page " + std::to_string(spec.page) + "/" +
                                              std::to_string(page_count(spec.total, spec.page_size)),
                                  "第 " + std::to_string(spec.page) + "/" +
                                      std::to_string(page_count(spec.total, spec.page_size)) + " 页");
    }

    for (const HubItem &item : spec.items) {
        form.controls.emplace_back(button(item.label, std::string(kActionOpenPrefix) + item.id));
    }

    if (spec.page > 1) {
        form.controls.emplace_back(
            button(key_or(messages, "menu.button.prev", locale, "Previous", "上一页"), kActionPrev));
    }
    if (spec.page < page_count(spec.total, spec.page_size)) {
        form.controls.emplace_back(button(key_or(messages, "menu.button.next", locale, "Next", "下一页"),
                                          kActionNext));
    }
    form.controls.emplace_back(button(key_or(messages, "menu.button.close", locale, "Close", "关闭"), kActionClose));
    return form;
}

FormModel MenuPages::build_section_page(Section section, const std::string &title,
                                        const std::vector<const CommandSpec *> &commands, IMessageService &messages,
                                        std::string_view locale, const std::string &balance_text)
{
    FormModel form;
    form.kind = FormKind::action;
    form.title = truncate_text(title.empty() ? std::string(section_id(section)) : title);
    if (!balance_text.empty()) {
        form.controls.emplace_back(FormLabel{truncate_text(balance_text)});
    }
    form.content = local_text(locale, "Choose a command; the usage will be shown in chat.",
                              "请选择命令，用法会显示在聊天栏中。");

    const std::string_view category = section_id(section);
    for (const CommandSpec *spec : commands) {
        if (spec == nullptr) {
            continue;
        }
        const std::string action = std::string(kActionHintPrefix) + std::string(category) + ":" +
                                   std::string(spec->name);
        form.controls.emplace_back(button(std::string(spec->usage), action));
    }
    form.controls.emplace_back(button(local_text(locale, "Main menu", "返回主菜单"), kActionReturnHub));
    form.controls.emplace_back(
        button(key_or(messages, "menu.button.close", locale, "Close", "关闭"), kActionClose));
    return form;
}

FormModel MenuPages::build_suicide_confirm(IMessageService &messages, std::string_view locale)
{
    FormModel form;
    form.kind = FormKind::message;
    form.title = key_or(messages, "suicide.confirm.title", locale, "Are you sure you want to die? This cannot be undone.",
                        "确定要自杀吗？此操作无法撤销。");
    form.content = local_text(locale, "Confirm within 15 seconds.", "请在 15 秒内确认，否则本次确认会失效。");
    form.controls.emplace_back(FormButton{key_or(messages, "suicide.confirm.button", locale, "Die", "自杀"), "", "",
                                          true});
    form.controls.emplace_back(FormButton{key_or(messages, "suicide.cancel.button", locale, "Cancel", "取消"), "", "",
                                          true});
    return form;
}

FormModel MenuPages::build_teleport_page(const TeleportPageView &view, IMessageService &messages,
                                         std::string_view locale)
{
    FormModel form;
    form.kind = FormKind::action;
    form.title = section_label(messages, Section::teleport, locale);
    const int pages = page_count(view.player_total, view.page_size);
    if (pages > 1) {
        form.content = page_label(view.page, pages, messages, locale);
    }

    if (view.page == 1) {
        for (const FormControl &control : view.pending) {
            form.controls.push_back(control);
        }
        if (!view.pending_captured) {
            form.controls.emplace_back(FormLabel{
                local_text(locale, "There is no pending teleport request.", "当前没有待处理的传送请求。")});
        }
        form.controls.emplace_back(FormDivider{});
    }

    form.controls.emplace_back(FormHeader{local_text(locale, "Online players", "在线玩家")});
    if (view.players.empty()) {
        form.controls.emplace_back(FormLabel{
            local_text(locale, "No other players are online right now.", "当前没有其他在线玩家。")});
    }
    else {
        for (const std::string &name : view.players) {
            form.controls.emplace_back(button(name, std::string(kActionTpaPrefix) + name));
        }
    }

    if (view.can_back) {
        form.controls.emplace_back(button(local_text(locale, "Return to last location", "返回上一次位置"),
                                          kActionTeleportBack));
    }
    if (view.can_spawn) {
        form.controls.emplace_back(button(local_text(locale, "Spawn", "出生点"), kActionTeleportSpawn));
    }
    append_navigation(form, view.page, pages, messages, locale);
    return form;
}

FormModel MenuPages::build_home_page(const HomePageView &view, IMessageService &messages, std::string_view locale)
{
    FormModel form;
    form.kind = FormKind::action;
    form.title = local_text(locale, "Your homes", "你的家");
    const int pages = page_count(view.total, view.page_size);
    if (pages > 1) {
        form.content = page_label(view.page, pages, messages, locale);
    }

    if (view.total == 0) {
        form.controls.emplace_back(FormLabel{messages.translate("home.none", {}, locale)});
    }
    for (const HomeRecord &home : view.homes) {
        form.controls.emplace_back(FormLabel{truncate_text(home.name + "  " + format_position(home.position))});
        form.controls.emplace_back(
            button(local_text(locale, "Teleport", "传送"), std::string(kActionHomePrefix) + home.name));
        if (view.can_delete) {
            form.controls.emplace_back(
                button(local_text(locale, "Delete", "删除"), std::string(kActionHomeDeletePrefix) + home.name));
        }
    }
    if (view.can_set) {
        form.controls.emplace_back(button(local_text(locale, "Set home", "设家"), kActionSetHome));
    }
    append_navigation(form, view.page, pages, messages, locale);
    return form;
}

FormModel MenuPages::build_warp_page(const WarpPageView &view, IMessageService &messages, std::string_view locale)
{
    FormModel form;
    form.kind = FormKind::action;
    form.title = section_label(messages, Section::warp, locale);
    const int pages = page_count(view.total, view.page_size);
    if (pages > 1) {
        form.content = page_label(view.page, pages, messages, locale);
    }
    if (view.total == 0) {
        form.controls.emplace_back(FormLabel{
            local_text(locale, "No warps are available to you.", "当前没有对你可用的传送点。")});
    }
    for (const WarpRecord &warp : view.warps) {
        form.controls.emplace_back(FormLabel{truncate_text(warp.name + "  " + format_position(warp.position))});
        form.controls.emplace_back(
            button(local_text(locale, "Teleport", "传送"), std::string(kActionWarpPrefix) + warp.name));
    }
    append_navigation(form, view.page, pages, messages, locale);
    return form;
}

FormModel MenuPages::build_set_home_modal(IMessageService &messages, std::string_view locale)
{
    (void)messages;
    FormModel form;
    form.kind = FormKind::modal;
    form.title = local_text(locale, "Set a home", "设置家");
    form.content = local_text(locale, "Enter the name of the new home.", "请输入新家的名称。");
    form.controls.emplace_back(FormInput{local_text(locale, "Home name", "家名称"), "home", std::nullopt});
    form.submit_text = local_text(locale, "Set home", "设家");
    return form;
}

FormModel MenuPages::build_delete_home_confirm(std::string_view home_name, IMessageService &messages,
                                                std::string_view locale)
{
    (void)messages;
    FormModel form;
    form.kind = FormKind::message;
    form.title = local_text(locale, "Delete home \"" + std::string(home_name) + "\"?",
                            "删除家 \"" + std::string(home_name) + "\"？");
    form.content = local_text(locale, "This cannot be undone.", "此操作无法撤销。");
    form.controls.emplace_back(FormButton{local_text(locale, "Delete", "删除"), "", "delete", true});
    form.controls.emplace_back(FormButton{local_text(locale, "Cancel", "取消"), "", "cancel", true});
    return form;
}

}  // namespace edi::menu