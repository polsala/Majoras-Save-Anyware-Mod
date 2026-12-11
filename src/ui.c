// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_game.h"
#include "recompconfig.h"
#include "recompui.h"
#include "recomputils.h"
#ifndef SA_PRODUCTION_ABI
#include "libc64/sprintf.h"
#endif

enum { UI_SORT = 20, UI_EDIT_FORM, UI_SETTINGS };

static RecompuiContext context;
static RecompuiResource panel, confirm, confirm_text, status_label, toast;
static RecompuiResource quick_confirm, quick_confirm_text;
static RecompuiResource recovery_panel, recovery_detail, retry_button, title_button;
static RecompuiResource slot_buttons[SA_SLOTS], detail, title, note, input_group, help;
static RecompuiResource slot_column;
static RecompuiResource name_input;
static u8 cached_rows[SA_NEXT_META * SA_SLOTS];
static unsigned selection;
static unsigned displayed_slots[SA_SLOTS];
static int visible, showing_toast, on_screen, sorted, editing, settings, confirming, quick_confirming;

static const RecompuiColor shade = { 12, 9, 24, 245 };
static const RecompuiColor card = { 32, 24, 51, 255 };
static const RecompuiColor gold = { 245, 204, 132, 255 };
static const RecompuiColor lilac = { 219, 204, 240, 255 };
static const RecompuiColor dim = { 6, 4, 14, 150 };

static const char* initial_name(unsigned slot) {
    static const char* const names[] = {
        "Slot 1", "Slot 2", "Slot 3", "Slot 4", "Quick Save",
        "Auto Save 1", "Auto Save 2", "Auto Save 3"
    };
    return names[slot];
}

static const char* slot_name(unsigned slot, const u8* metadata) {
    return metadata[SA_LABEL] ? (const char*)(metadata + SA_LABEL) : initial_name(slot);
}

static const char* status_name(unsigned status) {
    switch (status) {
        case SA_OK: return "Checkpoint";
        case SA_CORRUPT: return "Corrupt";
        case SA_INCOMPATIBLE: return "Incompatible";
        case SA_IO: return "Unavailable";
        default: return "Empty";
    }
}

static RecompuiResource box(RecompuiResource parent, RecompuiFlexDirection direction, float gap) {
    RecompuiResource result = recompui_create_element(context, parent);
    recompui_set_display(result, DISPLAY_FLEX);
    recompui_set_flex_direction(result, direction);
    recompui_set_gap(result, gap, UNIT_DP);
    return result;
}

static void format_stamp(u32 seconds, char* out) {
    static const unsigned days_per_month[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    unsigned days = seconds / 86400;
    unsigned year = 1970;
    unsigned month = 0;
    while (year < 2106) {
        unsigned length = 365 + (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        if (days < length) {
            break;
        }
        days -= length;
        ++year;
    }
    while (month < 11) {
        const unsigned length = days_per_month[month] + (month == 1 && year % 4 == 0 &&
                                                        (year % 100 != 0 || year % 400 == 0));
        if (days < length) {
            break;
        }
        days -= length;
        ++month;
    }
    sprintf(out, "%04u-%02u-%02u %02u:%02u UTC", year, month + 1, days + 1,
            (seconds / 3600) % 24, (seconds / 60) % 60);
}

static void render_detail(void) {
    const u8* meta = cached_rows + selection * SA_NEXT_META;
    const unsigned status = sa_get(meta + SA_STATUS, 4);
    char summary[512];
    char heading[96];
    const char* const forms[] = { "Fierce Deity", "Goron", "Zora", "Deku", "Human" };

    sprintf(heading, "%s%s", slot_name(selection, meta), meta[SA_LOCKED] ? "  |  Protected" : "");
    recompui_set_text(title, heading);
    recompui_set_input_text(name_input, (const char*)(meta + SA_LABEL));
    if (status == SA_OK) {
        char date[48];
        const unsigned minutes = (sa_get(meta + SA_CLOCK, 2) * 1440u) >> 16;
        const s16 scene = (s16)sa_get(meta + SA_SCENE, 2);
        const unsigned health = sa_get(meta + SA_HEALTH, 2);
        format_stamp(sa_get(meta + SA_STAMP + 4, 4), date);
        const unsigned world = meta[SA_WORLD];
        const char* action = meta[SA_FIDELITY] == SA_FIDELITY_LOCOMOTION ? "Ground movement resumes." :
                             meta[SA_ACTION] == SA_PLAYER_TURN ? "Grounded turning resumes." :
                             "Link resumes standing.";
        const char* actors = world & SA_WORLD_IDENTITIES ? "Recorded actor state resumes." :
                             world & SA_WORLD_RECORDED ? "Legacy actor records resume." :
                             "Legacy checkpoint. Actors rebuild from scene flags.";
        sprintf(summary, "%s  /  Scene %d  /  Room %u\nDay %u at %02u:%02u  |  %s  |  Health %u.%02u hearts\n%s\n%s %s\n%s%s%s%s%s%s",
                sa_scene_name(scene), scene, meta[SA_ROOM], meta[SA_DAY], minutes / 60, minutes % 60,
                meta[SA_FORM] < ARRAY_COUNT(forms) ? forms[meta[SA_FORM]] : "Unknown",
                health / 16, (health % 16) * 100 / 16, date,
                action, meta[SA_ENVIRONMENT] ? "Weather settings resume. Camera and animation rebuild." :
                                               "Camera, animation and weather rebuild.",
                actors,
                world & SA_WORLD_PUZZLES_REBUILD ? " Some puzzle actors rebuild." : "",
                world & SA_WORLD_COMBAT_REBUILD ? " Combat actors rebuild." : "",
                world & SA_WORLD_NPCS_REBUILD ? " NPC behavior rebuilds." : "",
                world & SA_WORLD_OTHER_REBUILD ? " Some other actors rebuild." : "",
                meta[SA_BACKUP_USED] ? " Previous generation recovered from backup." :
                meta[SA_BACKUP_AVAILABLE] ? " Previous generation available." : "");
        recompui_set_input_text(note, (const char*)(meta + SA_NOTE));
    } else {
        sprintf(summary, "%s. %s", status_name(status),
                status == SA_INCOMPATIBLE ? "This checkpoint uses another snapshot format or runtime." :
                status == SA_CORRUPT ? "The checkpoint and its backup failed integrity checks." :
                "Choose Save Game to create a checkpoint.");
        recompui_set_input_text(note, "");
    }
    recompui_set_text(detail, summary);
}

static void render_rows(void) {
    for (unsigned i = 0; i < SA_SLOTS; ++i) {
        displayed_slots[i] = i;
    }
    if (sorted) {
        for (unsigned i = 1; i < SA_SLOTS; ++i) {
            const unsigned selected = displayed_slots[i];
            const unsigned stamp = sa_get(cached_rows + selected * SA_NEXT_META + SA_STAMP + 4, 4);
            unsigned j = i;
            while (j > 0 && stamp > sa_get(cached_rows + displayed_slots[j - 1] * SA_NEXT_META + SA_STAMP + 4, 4)) {
                displayed_slots[j] = displayed_slots[j - 1];
                --j;
            }
            displayed_slots[j] = selected;
        }
    }
    for (unsigned i = 0; i < SA_SLOTS; ++i) {
        const unsigned slot = displayed_slots[i];
        const u8* meta = cached_rows + slot * SA_NEXT_META;
        char text[100];
        sprintf(text, "%s%s  |  %s", slot == selection ? "> " : "", slot_name(slot, meta),
                status_name(sa_get(meta + SA_STATUS, 4)));
        recompui_set_text(slot_buttons[i], text);
    }
    render_detail();
}

static void callback(RecompuiResource res, const RecompuiEventData* event, void* data) {
    const unsigned value = (unsigned)data;
    if (event->type != UI_EVENT_CLICK) {
        return;
    }
    if (confirming && value != SA_UI_CONFIRM && value != SA_UI_CANCEL && value != SA_UI_CLOSE) {
        return;
    }
    if (value >= 32 && value < 32 + SA_SLOTS) {
        selection = displayed_slots[value - 32];
        render_rows();
        sa_request(SA_UI_SELECT, selection, NULL, NULL);
    } else if (value == UI_SORT) {
        sorted = !sorted;
        render_rows();
    } else if (value == UI_EDIT_FORM) {
        editing = !editing;
        recompui_set_display(input_group, editing ? DISPLAY_FLEX : DISPLAY_NONE);
    } else if (value == UI_SETTINGS) {
        settings = !settings;
        recompui_set_display(help, settings ? DISPLAY_BLOCK : DISPLAY_NONE);
    } else {
        sa_request((SaAction)value, selection, NULL, NULL);
    }
}

static void save_edit(RecompuiResource res, const RecompuiEventData* event, void* data) {
    if (event->type == UI_EVENT_CLICK && !confirming) {
        char* new_name = recompui_get_input_text(name_input);
        char* description = recompui_get_input_text(note);
        sa_request(SA_UI_EDIT, selection, new_name, description);
        if (new_name) {
            recomp_free(new_name);
        }
        if (description) {
            recomp_free(description);
        }
    }
}

static RecompuiResource button(RecompuiResource parent, const char* caption, unsigned command, int primary) {
    RecompuiResource result = recompui_create_button(context, parent, caption, primary ? BUTTONSTYLE_PRIMARY : BUTTONSTYLE_SECONDARY);
    recompui_register_callback(result, command == SA_UI_EDIT ? save_edit : callback, (void*)command);
    recompui_set_tab_index(result, TAB_INDEX_AUTO);
    recompui_set_font_size(result, 24, UNIT_DP);
    return result;
}

void sa_ui_init(void) {
    context = recompui_create_context();
    recompui_open_context(context);
    const RecompuiResource root = recompui_context_root(context);
    recompui_set_position(root, POSITION_ABSOLUTE);
    recompui_set_top(root, 0, UNIT_DP);
    recompui_set_bottom(root, 0, UNIT_DP);
    recompui_set_left(root, 0, UNIT_DP);
    recompui_set_right(root, 0, UNIT_DP);
    recompui_set_width_auto(root);
    recompui_set_height_auto(root);
    recompui_set_display(root, DISPLAY_FLEX);
    recompui_set_justify_content(root, JUSTIFY_CONTENT_CENTER);
    recompui_set_align_items(root, ALIGN_ITEMS_CENTER);
    recompui_set_flex_direction(root, FLEX_DIRECTION_COLUMN);

    panel = box(root, FLEX_DIRECTION_COLUMN, 14);
    recompui_set_width(panel, 92, UNIT_PERCENT);
    recompui_set_max_width(panel, 1220, UNIT_DP);
    recompui_set_max_height(panel, 980, UNIT_DP);
    recompui_set_overflow_y(panel, OVERFLOW_AUTO);
    recompui_set_padding(panel, 32, UNIT_DP);
    recompui_set_border_radius(panel, 15, UNIT_DP);
    recompui_set_border_width(panel, 2, UNIT_DP);
    recompui_set_border_color(panel, &gold);
    recompui_set_background_color(panel, &shade);

    RecompuiResource header = box(panel, FLEX_DIRECTION_ROW, 12);
    recompui_set_justify_content(header, JUSTIFY_CONTENT_SPACE_BETWEEN);
    RecompuiResource name = recompui_create_label(context, header, "Save Anywhere", LABELSTYLE_LARGE);
    recompui_set_color(name, &gold);
    button(header, "Close", SA_UI_CLOSE, false);

    status_label = recompui_create_label(context, panel, "Checking gameplay…", LABELSTYLE_SMALL);
    recompui_set_color(status_label, &lilac);
    const RecompuiResource body = box(panel, FLEX_DIRECTION_ROW, 20);
    slot_column = box(body, FLEX_DIRECTION_COLUMN, 6);
    recompui_set_width(slot_column, 40, UNIT_PERCENT);
    for (unsigned i = 0; i < SA_SLOTS; ++i) {
        slot_buttons[i] = button(slot_column, initial_name(i), 32 + i, false);
        recompui_set_width(slot_buttons[i], 100, UNIT_PERCENT);
    }

    RecompuiResource right = box(body, FLEX_DIRECTION_COLUMN, 10);
    recompui_set_width(right, 60, UNIT_PERCENT);
    recompui_set_background_color(right, &card);
    recompui_set_padding(right, 20, UNIT_DP);
    recompui_set_border_radius(right, 12, UNIT_DP);
    title = recompui_create_label(context, right, "Checkpoint", LABELSTYLE_NORMAL);
    recompui_set_color(title, &gold);
    detail = recompui_create_label(context, right, "", LABELSTYLE_SMALL);
    recompui_set_color(detail, &lilac);

    RecompuiResource actions = box(right, FLEX_DIRECTION_ROW, 8);
    button(actions, "Save Game", SA_UI_SAVE, true);
    button(actions, "Load Game", SA_UI_LOAD, false);
    RecompuiResource quick = box(right, FLEX_DIRECTION_ROW, 8);
    button(quick, "Quick Save", SA_UI_QUICK_SAVE, false);
    button(quick, "Quick Load", SA_UI_QUICK_LOAD, false);
    RecompuiResource manage = box(right, FLEX_DIRECTION_ROW, 8);
    button(manage, "Manage Saves", UI_EDIT_FORM, false);
    button(manage, "Sort Saves", UI_SORT, false);
    button(manage, "Settings", UI_SETTINGS, false);
    help = recompui_create_label(context, right,
        "Set shortcuts, autosave slots and notifications under Save Anywhere in the Recompiled Mods menu.",
        LABELSTYLE_SMALL);
    recompui_set_display(help, DISPLAY_NONE);
    input_group = box(right, FLEX_DIRECTION_COLUMN, 7);
    recompui_create_label(context, input_group, "Save name", LABELSTYLE_SMALL);
    name_input = recompui_create_textinput(context, input_group);
    recompui_create_label(context, input_group, "Description", LABELSTYLE_SMALL);
    note = recompui_create_textinput(context, input_group);
    RecompuiResource edit = box(input_group, FLEX_DIRECTION_ROW, 8);
    button(edit, "Apply", SA_UI_EDIT, true);
    button(edit, "Protect", SA_UI_PROTECT, false);
    button(edit, "Delete", SA_UI_DELETE, false);
    recompui_set_display(input_group, DISPLAY_NONE);

    confirm = box(panel, FLEX_DIRECTION_COLUMN, 8);
    confirm_text = recompui_create_label(context, confirm, "", LABELSTYLE_NORMAL);
    recompui_set_color(confirm_text, &gold);
    RecompuiResource choices = box(confirm, FLEX_DIRECTION_ROW, 9);
    button(choices, "Confirm", SA_UI_CONFIRM, true);
    button(choices, "Cancel", SA_UI_CANCEL, false);
    recompui_set_display(confirm, DISPLAY_NONE);

    quick_confirm = box(root, FLEX_DIRECTION_COLUMN, 12);
    recompui_set_width(quick_confirm, 80, UNIT_PERCENT);
    recompui_set_max_width(quick_confirm, 680, UNIT_DP);
    recompui_set_padding(quick_confirm, 24, UNIT_DP);
    recompui_set_background_color(quick_confirm, &shade);
    recompui_set_border_radius(quick_confirm, 12, UNIT_DP);
    quick_confirm_text = recompui_create_label(context, quick_confirm, "", LABELSTYLE_NORMAL);
    choices = box(quick_confirm, FLEX_DIRECTION_ROW, 9);
    button(choices, "Load Quick Save", SA_UI_CONFIRM, true);
    button(choices, "Cancel", SA_UI_CANCEL, false);
    recompui_set_display(quick_confirm, DISPLAY_NONE);

    recovery_panel = box(root, FLEX_DIRECTION_COLUMN, 14);
    recompui_set_width(recovery_panel, 84, UNIT_PERCENT);
    recompui_set_max_width(recovery_panel, 820, UNIT_DP);
    recompui_set_padding(recovery_panel, 30, UNIT_DP);
    recompui_set_background_color(recovery_panel, &shade);
    recompui_set_border_radius(recovery_panel, 14, UNIT_DP);
    RecompuiResource recovery_heading = recompui_create_label(context, recovery_panel, "Checkpoint recovery", LABELSTYLE_LARGE);
    recompui_set_color(recovery_heading, &gold);
    recompui_create_label(context, recovery_panel,
        "Gameplay is suspended because the checkpoint could not be verified. "
        "Return to the title screen to reopen your original file. If that option is unavailable, close and reopen Zelda 64: Recompiled.",
        LABELSTYLE_SMALL);
    recovery_detail = recompui_create_label(context, recovery_panel, "", LABELSTYLE_SMALL);
    retry_button = button(recovery_panel, "Retry previous location", SA_UI_RETRY_RECOVERY, true);
    title_button = button(recovery_panel, "Return to title screen", SA_UI_RETURN_TITLE, false);
    recompui_set_display(recovery_panel, DISPLAY_NONE);

    toast = recompui_create_label(context, root, "", LABELSTYLE_SMALL);
    recompui_set_position(toast, POSITION_ABSOLUTE);
    recompui_set_right(toast, 36, UNIT_DP);
    recompui_set_top(toast, 42, UNIT_DP);
    recompui_set_background_color(toast, &shade);
    recompui_set_color(toast, &gold);
    recompui_set_padding(toast, 18, UNIT_DP);
    recompui_set_border_radius(toast, 10, UNIT_DP);
    recompui_set_display(toast, DISPLAY_NONE);
    recompui_set_display(panel, DISPLAY_NONE);
    recompui_set_context_captures_input(context, false);
    recompui_set_context_captures_mouse(context, false);
    recompui_close_context(context);
}

static void sync_visibility(void) {
    const int show = visible || showing_toast;
    if (show == on_screen) {
        return;
    }
    on_screen = show;
    if (show) {
        recompui_show_context(context);
    } else {
        recompui_hide_context(context);
    }
}

static void open_modal(RecompuiResource content) {
    if (!visible) {
        visible = true;
        recompui_open_context(context);
        const RecompuiResource root = recompui_context_root(context);
        recompui_set_background_color(root, &dim);
        recompui_set_display(content, DISPLAY_FLEX);
        recompui_set_context_captures_input(context, true);
        recompui_set_context_captures_mouse(context, true);
        recompui_close_context(context);
        sync_visibility();
    }
}

void sa_ui_open(void) {
    if (!visible && recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] save manager opened\n");
    }
    open_modal(panel);
}

void sa_ui_close(void) {
    if (visible) {
        static const RecompuiColor transparent = { 0, 0, 0, 0 };
        visible = false;
        recompui_open_context(context);
        recompui_set_background_color(recompui_context_root(context), &transparent);
        recompui_set_display(panel, DISPLAY_NONE);
        recompui_set_display(confirm, DISPLAY_NONE);
        recompui_set_display(quick_confirm, DISPLAY_NONE);
        quick_confirming = false;
        confirming = false;
        recompui_set_display(recovery_panel, DISPLAY_NONE);
        recompui_set_context_captures_input(context, false);
        recompui_set_context_captures_mouse(context, false);
        recompui_close_context(context);
        sync_visibility();
    }
}

void sa_ui_recovery(const char* message, bool can_retry, bool can_return) {
    open_modal(recovery_panel);
    recompui_open_context(context);
    recompui_set_display(panel, DISPLAY_NONE);
    recompui_set_text(recovery_detail, message);
    recompui_set_display(retry_button, can_retry ? DISPLAY_BLOCK : DISPLAY_NONE);
    recompui_set_display(title_button, can_return ? DISPLAY_BLOCK : DISPLAY_NONE);
    recompui_set_display(recovery_panel, DISPLAY_FLEX);
    recompui_close_context(context);
}

int sa_ui_visible(void) {
    return visible;
}

void sa_ui_status(const char* status) {
    recompui_open_context(context);
    recompui_set_text(status_label, status);
    recompui_close_context(context);
}

void sa_ui_slots(const u8* rows, unsigned active_slot) {
    selection = active_slot;
    Lib_MemCpy(cached_rows, (void*)rows, sizeof(cached_rows));
    recompui_open_context(context);
    render_rows();
    recompui_close_context(context);
}

void sa_ui_notify(const char* status) {
    recompui_open_context(context);
    recompui_set_text(toast, status);
    recompui_set_display(toast, DISPLAY_BLOCK);
    recompui_close_context(context);
    showing_toast = true;
    sync_visibility();
}

void sa_ui_expire(void) {
    showing_toast = false;
    recompui_open_context(context);
    recompui_set_display(toast, DISPLAY_NONE);
    recompui_close_context(context);
    sync_visibility();
}

void sa_ui_confirm(const char* question, const u8* quick_metadata) {
    char message[256];
    if (quick_metadata) {
        char date[48];
        format_stamp(sa_get(quick_metadata + SA_STAMP + 4, 4), date);
        const unsigned minutes = (sa_get(quick_metadata + SA_CLOCK, 2) * 1440u) >> 16;
        const s16 scene = (s16)sa_get(quick_metadata + SA_SCENE, 2);
        sprintf(message, "%s\n%s, room %u. Day %u at %02u:%02u\n%s%s\nResume this checkpoint?",
                slot_name(SA_QUICK, quick_metadata), sa_scene_name(scene), quick_metadata[SA_ROOM],
                quick_metadata[SA_DAY], minutes / 60, minutes % 60, date,
                quick_metadata[SA_BACKUP_USED] ? " (previous generation)" : "");
        sa_ui_close();
        open_modal(quick_confirm);
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] Quick Load confirmation snapshot=%08x%08x\n",
                          sa_get(quick_metadata + SA_GENERATION, 4), sa_get(quick_metadata + SA_GENERATION + 4, 4));
        }
        confirming = quick_confirming = true;
        recompui_open_context(context);
        recompui_set_text(quick_confirm_text, message);
        recompui_close_context(context);
        return;
    }
    const u8* metadata = cached_rows + selection * SA_NEXT_META;
    sprintf(message, "%s\n%s", slot_name(selection, metadata), question);
    confirming = true;
    recompui_open_context(context);
    recompui_set_text(confirm_text, message);
    recompui_set_display(confirm, DISPLAY_FLEX);
    recompui_close_context(context);
}

void sa_ui_close_confirm(void) {
    if (quick_confirming) {
        sa_ui_close();
        return;
    }
    confirming = false;
    recompui_open_context(context);
    recompui_set_display(confirm, DISPLAY_NONE);
    recompui_close_context(context);
}
