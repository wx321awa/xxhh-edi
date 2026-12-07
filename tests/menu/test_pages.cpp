// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Pure FormModel builder tests: no server, no forms service.

#include <string>
#include <vector>

#include "menu_pages.h"
#include "test_harness.h"
#include "test_helpers.h"

#include "menu_fixture.h"

using namespace edi;

MENU_TEST_CASE(pages_hub_renders_items_and_pager)
{
    menutest::Fixture fixture;
    menu::HubPageSpec spec;
    spec.items.push_back(menu::HubItem{"home", "Homes", 20, false});
    spec.items.push_back(menu::HubItem{"warp", "Warps", 30, false});
    spec.page = 2;
    spec.page_size = 1;  // deliberately small: pager math must still use total
    spec.total = 3;

    const FormModel form = menu::MenuPages::build_hub(spec, fixture.messages, "en_US");
    MENU_CHECK_EQ(form.kind, FormKind::action);
    MENU_CHECK_EQ(form.title, std::string("xxhh menu"));
    MENU_CHECK_EQ(form.content, std::string("Page 2/3"));
    MENU_CHECK(menutest::has_button(form, "open:home"));
    MENU_CHECK(menutest::has_button(form, "open:warp"));
    MENU_CHECK(menutest::has_button(form, kActionPrev));
    MENU_CHECK(menutest::has_button(form, kActionNext));
    MENU_CHECK(menutest::has_button(form, kActionClose));
    MENU_CHECK_EQ(menutest::button_count(form), 5);
    MENU_CHECK_EQ(menutest::button_text(form, kActionNext), std::string("Next"));
}

MENU_TEST_CASE(pages_section_lists_usage_and_back)
{
    menutest::Fixture fixture;
    std::vector<const CommandSpec *> commands;
    for (const CommandSpec &spec : kCommands) {
        if (spec.name == "home" || spec.name == "sethome") {
            commands.push_back(&spec);
        }
    }

    const FormModel form = menu::MenuPages::build_section_page(menu::Section::home, "Homes", commands,
                                                               fixture.messages, "en_US",
                                                               "Balance: 1.00 Coins");
    MENU_CHECK_EQ(form.kind, FormKind::action);
    MENU_CHECK_EQ(form.title, std::string("Homes"));
    MENU_CHECK(menutest::has_button(form, "hint:home:home"));
    MENU_CHECK(menutest::has_button(form, "hint:home:sethome"));
    MENU_CHECK_EQ(menutest::button_text(form, "hint:home:home"), std::string("/home [name: string]"));
    MENU_CHECK(menutest::has_button(form, menu::kActionReturnHub));
    MENU_CHECK(menutest::has_button(form, kActionClose));
    MENU_CHECK_EQ(menutest::button_count(form), 4);
    MENU_CHECK_EQ(form.controls.size(), std::size_t{5});
}

MENU_TEST_CASE(pages_section_localizes_to_chinese)
{
    menutest::Fixture fixture;
    fixture.locale = "zh_CN";
    const FormModel form = menu::MenuPages::build_section_page(menu::Section::teleport, "传送", {},
                                                               fixture.messages, "zh_CN");
    MENU_CHECK_EQ(form.content, std::string("请选择命令，用法会显示在聊天栏中。"));
    MENU_CHECK_EQ(menutest::button_text(form, menu::kActionReturnHub), std::string("返回主菜单"));
}

MENU_TEST_CASE(pages_suicide_is_a_message_form)
{
    menutest::Fixture fixture;
    const FormModel form = menu::MenuPages::build_suicide_confirm(fixture.messages, "en_US");
    MENU_CHECK_EQ(form.kind, FormKind::message);
    MENU_CHECK_EQ(form.title, std::string("Are you sure you want to die? This cannot be undone."));
    MENU_REQUIRE(form.controls.size() == 2);
    MENU_CHECK_EQ(std::get<FormButton>(form.controls[0]).text, std::string("Die"));
    MENU_CHECK_EQ(std::get<FormButton>(form.controls[1]).text, std::string("Cancel"));
}

MENU_TEST_CASE(pages_suicide_localizes_to_chinese)
{
    menutest::Fixture fixture;
    const FormModel form = menu::MenuPages::build_suicide_confirm(fixture.messages, "zh_CN");
    MENU_CHECK_EQ(form.title, std::string("确定要自杀吗？此操作无法撤销。"));
    MENU_REQUIRE(form.controls.size() == 2);
    MENU_CHECK_EQ(std::get<FormButton>(form.controls[0]).text, std::string("自杀"));
    MENU_CHECK_EQ(std::get<FormButton>(form.controls[1]).text, std::string("取消"));
}