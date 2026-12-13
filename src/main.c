// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_game.h"
#include "sa_deferred.h"
#include "modding.h"
#include "recompconfig.h"
#include "recomputils.h"
#ifndef SA_PRODUCTION_ABI
#include "regs.h"
#endif

RECOMP_IMPORT(".", int save_anywhere_storage(unsigned command, const unsigned char* original, u8* wire));

typedef struct Request {
    SaAction action;
    unsigned slot;
    char name[SA_NAME];
    char description[SA_DESCRIPTION];
    int invalid;
    u8 expected[8];
    u32 listing;
} Request;

static Request incoming, confirmed;
static u8 wire[SA_WIRE_SIZE];
static u8 rows[SA_NEXT_META * SA_SLOTS];
static u8 listed_identity[SA_ID_SIZE];
static u8 operation_identity[SA_ID_SIZE];
static u8 operation_path[SA_PATH_MAX];
static u8 listed_path[SA_PATH_MAX];
static int have_listing;
static u32 listing_generation;
static int refresh;
static int busy;
static bool storage_ready;
static SaCommand disk_command;
static unsigned operation_slot;
static OSTime operation_start;
static OSTime wait_until;
static OSTime load_wait_until;
static OSTime toast_until;
static bool progress_toast;
static OSTime next_auto;
static unsigned next_auto_slot;
static int deferred;
static u32 defer_session;
static unsigned defer_slot;
static u8 defer_expected[8];
static u8 defer_identity[SA_ID_SIZE];
static u8 defer_path[SA_PATH_MAX];
static int waited_to_capture;
static u16 claimed_buttons;
static u16 previous_buttons;
static u16 pending_modifier;
static u16 modifier_release;
static u16 latched_direction;
static bool ambiguous_directions;
static bool modal_input;
static bool read_confirmation;
static unsigned shortcut_setting;
static OSTime next_shortcut_check;
static bool frame_suspended;
static OSTime manager_timer_hold;
static FrameAdvanceContext frame_advance_before;
static Input controller_before;
static Input debug_controller_before;
static Camera* held_cameras[NUM_CAMS];
static s16 camera_status[NUM_CAMS];
static SaCheckpoint image;
static SaCheckpoint decoded_capture;
static u32 session = 1;
static u32 next_operation;
static u32 operation_id;
static u32 operation_session;
static int operation_abandoned;
static unsigned selected;
static const char* safety_text;

unsigned sa_elapsed_us(OSTime start) {
    const OSTime ticks = osGetTime() - start;
    const u32 value = ticks > 0xffffffffu ? 0xffffffffu : (u32)ticks;
    return (value / 3000u) * 64u + (value % 3000u) * 64u / 3000u;
}

void sa_clear_notification(void) {
    if (progress_toast || toast_until) {
        progress_toast = false;
        toast_until = 0;
        sa_ui_expire();
    }
}

void sa_report(const char* message, bool always) {
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] %s\n", message);
    }
    sa_ui_status(message);
    safety_text = NULL;
    if (always || recomp_get_config_u32("notifications") == 0) {
        progress_toast = false;
        sa_ui_notify(message);
        toast_until = osGetTime() + OS_USEC_TO_CYCLES(3400000);
    } else if (progress_toast) {
        sa_clear_notification();
    }
}

void sa_progress(const char* message) {
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] %s\n", message);
    }
    progress_toast = true;
    toast_until = 0;
    sa_ui_notify(message);
}

static void report_status(SaStatus status) {
    switch (status) {
        case SA_EMPTY: sa_report("This slot is empty.", true); break;
        case SA_CORRUPT: sa_report("Checkpoint integrity check failed.", true); break;
        case SA_INCOMPATIBLE: sa_report("Checkpoint identity, version, or contents are incompatible.", true); break;
        case SA_PROTECTED: sa_report("This checkpoint is protected.", true); break;
        case SA_CHANGED: sa_report("This slot changed. Review it again before writing.", true); break;
        case SA_COMMIT_UNCERTAIN: sa_report("The disk change may have committed. Refresh the slot before retrying.", true); break;
        case SA_INVALID: sa_report("Invalid checkpoint request. Check that the NRM and storage library match.", true); break;
        default: sa_report("Storage operation could not be confirmed. Review the slot before retrying.", true); break;
    }
}

static int copy_text(char* destination, unsigned capacity, const char* source) {
    bzero(destination, capacity);
    if (source == NULL) {
        return true;
    }
    for (unsigned i = 0; i < capacity; ++i) {
        const unsigned char c = source[i];
        if (c == 0) {
            return true;
        }
        if (i == capacity - 1 || c < 32 || c > 126 || c == '<' || c == '>' || c == '&') {
            return false;
        }
        destination[i] = c;
    }
    return false;
}

void sa_request(SaAction action, unsigned slot, const char* name, const char* description) {
    if (incoming.action) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] skipped action=%u pending_action=%u\n", action, incoming.action);
        }
        return;
    }
    bzero(&incoming, sizeof(incoming));
    incoming.action = action;
    incoming.slot = slot;
    if (action == SA_UI_EDIT) {
        const int valid_name = copy_text(incoming.name, sizeof(incoming.name), name);
        const int valid_description = copy_text(incoming.description, sizeof(incoming.description), description);
        incoming.invalid = !valid_name || !valid_description;
    }
}

static int same_identity(const u8* a, const u8* b) {
    for (unsigned i = 0; i < SA_ID_SIZE; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

int sa_profile_is(const u8* expected) {
    u8* path = recomp_get_save_file_path();
    if (path == NULL) {
        return false;
    }
    int matches = false;
    for (unsigned i = 0; i < sizeof(operation_path); ++i) {
        if (path[i] != expected[i]) {
            break;
        }
        if (path[i] == 0) {
            matches = true;
            break;
        }
    }
    recomp_free(path);
    return matches;
}

static unsigned copy_profile(const u8* path, u8* destination) {
    for (unsigned i = 0; i < SA_PATH_MAX; ++i) {
        destination[i] = path[i];
        if (path[i] == 0) {
            return i + 1;
        }
    }
    return 0;
}

static int start_disk(SaCommand command, unsigned slot) {
    if (!storage_ready) {
        report_status(SA_INVALID);
        return false;
    }
    if (busy || !sa_identity(wire + SA_ID)) {
        sa_report("Storage is busy or the original save slot could not be identified.", true);
        return false;
    }
    unsigned char* path = recomp_get_save_file_path();
    if (path == NULL) {
        sa_report("The runtime did not provide the original save path.", true);
        return false;
    }
    const unsigned length = copy_profile(path, operation_path);
    if (!length) {
        recomp_free(path);
        sa_report("The original save path is too long.", true);
        return false;
    }
    sa_put(wire + SA_SLOT, 4, slot);
    Lib_MemCpy(operation_identity, wire + SA_ID, SA_ID_SIZE);
    if (++next_operation == 0) {
        ++next_operation;
    }
    sa_put(wire + SA_OPERATION, 4, next_operation);
    sa_put(wire + SA_SESSION, 4, session);
    sa_put(wire + SA_PATH_SIZE, 4, length);
    sa_put(wire + SA_PROTOCOL, 4, SA_PROTOCOL_MAGIC);
    const int status = save_anywhere_storage(command, path, wire);
    recomp_free(path);
    if (status != SA_OK) {
        report_status(status);
        return false;
    }
    operation_id = next_operation;
    operation_session = session;
    operation_abandoned = false;
    disk_command = command;
    operation_slot = slot;
    operation_start = osGetTime();
    busy = true;
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] submitted op=%u session=%u command=%u original_slot=%u checkpoint_slot=%u\n",
                      operation_id, operation_session, command, operation_identity[0], slot);
    }
    return true;
}

static void update_listing(void) {
    if (!busy && !load_wait_until && refresh && sa_ui_visible() && !confirmed.action) {
        refresh = false;
        start_disk(SA_LIST, 0);
    }
}

u32 sa_payload_digest(const u8* data, unsigned size) {
    u32 hash = 2166136261u;
    for (unsigned i = 0; i < size; ++i) {
        hash = (hash ^ data[i]) * 16777619u;
    }
    return hash;
}

static void log_capture_restriction(PlayState* play, const char* reason) {
    if (!recomp_get_config_u32("diagnostics")) {
        return;
    }
    const Player* p = GET_PLAYER(play);
    recomp_printf("[Save Anywhere] capture policy scene=%d: %s\n", play->sceneId, reason);
    recomp_printf("[Save Anywhere] pause=%d message=%d cutscene=%d mode=%d next_time=%04x next_cs=%04x trigger=%d event17=%d game_over=%d\n",
                  play->pauseCtx.state, play->msgCtx.msgMode, play->csCtx.state, Play_InCsMode(play),
                  gSaveContext.nextDayTime, gSaveContext.nextCutsceneIndex, gSaveContext.cutsceneTrigger,
                  CHECK_EVENTINF(EVENTINF_17), play->gameOverCtx.state);
    if (p) {
        recomp_printf("[Save Anywhere] player form=%d floor_bg=%d bg_flags=%04x health=%d minigame=%d magic=%d\n",
                      p->transformation, p->actor.floorBgId, p->actor.bgCheckFlags,
                      gSaveContext.save.saveInfo.playerData.health, gSaveContext.minigameStatus, gSaveContext.magicState);
    }
}

static void set_metadata(const SaCheckpoint* s) {
    sa_put(wire + SA_SCENE, 2, s->scene);
    wire[SA_ROOM] = s->room;
    wire[SA_DAY] = s->save.day;
    sa_put(wire + SA_CLOCK, 2, s->save.time);
    wire[SA_FORM] = s->save.playerForm;
    wire[SA_FIDELITY] = s->on_foot_movement ? SA_FIDELITY_LOCOMOTION : SA_FIDELITY_REBUILT;
    sa_put(wire + SA_HEALTH, 2, s->save.saveInfo.playerData.health);
}

static void capture(PlayState* play, unsigned slot, const u8* expected) {
    const OSTime start = osGetTime();
    CollisionPoly* floor;
    f32 height;
    s32 floor_bg;
    sa_capture(play, &image);
    const OSTime actor_start = osGetTime();
    const bool actors_valid = sa_world_capture(play, &image.world) && sa_world_floor_capture(play, &image);
    const unsigned actor_us = sa_elapsed_us(actor_start);
    const OSTime validation_start = osGetTime();
    if (!actors_valid || !sa_participants_capture(play, &image.participants) ||
        !sa_checkpoint_valid(&image) ||
        !sa_find_floor(play, GET_PLAYER(play), &image.position, sa_world_floor(play, &image), &floor, &height, &floor_bg)) {
        sa_report("Save unavailable. The room, floor, or save fields could not be verified.", true);
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] rejected capture scene=%d room=%d entrance=%04x form=%d\n",
                          image.scene, image.room, image.save.entrance, image.save.playerForm);
        }
        return;
    }
    const unsigned validation_us = sa_elapsed_us(validation_start);
    const u32 capture_us = sa_elapsed_us(start);
    const OSTime serial_start = osGetTime();
    const int size = sa_checkpoint_codec(&image, wire + SA_DATA, SA_PAYLOAD_MAX, false);
    const unsigned encode_us = sa_elapsed_us(serial_start);
    if (size == 0 || !sa_checkpoint_codec(&decoded_capture, wire + SA_DATA, size, true) ||
        !sa_checkpoint_valid(&decoded_capture)) {
        report_status(SA_INVALID);
        return;
    }
    sa_put(wire + SA_SIZE, 4, size);
    set_metadata(&image);
    Lib_MemCpy(wire + SA_EXPECTED, (void*)expected, 8);
    if (start_disk(SA_WRITE, slot)) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] capture scene=%d room=%d day=%d clock=%u size=%d digest=%08x capture_us=%u encode_us=%u actors_us=%u validation_us=%u\n",
                          image.scene, image.room, image.save.day, image.save.time, size,
                          sa_payload_digest(wire + SA_DATA, size), capture_us, encode_us, actor_us, validation_us);
            const Player* p = GET_PLAYER(play);
            recomp_printf("[Save Anywhere] captured position millimeters=%d,%d,%d actors=%u omitted=%02x form=%d action=%u\n",
                          (s32)(image.position.x * 1000.0f), (s32)(image.position.y * 1000.0f),
                          (s32)(image.position.z * 1000.0f), image.world.count, image.world.coverage & SA_WORLD_REBUILD_MASK,
                          p->transformation, image.player_action);
        }
        sa_progress(waited_to_capture ? "Saving checkpoint from a later supported frame…" : "Saving checkpoint…");
    }
}

static void poll_disk(PlayState* play) {
    if (!busy) {
        return;
    }
    const SaStatus result = save_anywhere_storage(SA_POLL, NULL, wire);
    if (result == SA_BUSY) {
        if (operation_session == session && !operation_abandoned &&
            osGetTime() - operation_start > OS_SEC_TO_CYCLES(10)) {
            operation_abandoned = true;
            sa_report(disk_command == SA_READ || disk_command == SA_LIST ?
                      "Storage timed out. The pending read will be discarded." :
                      "Storage is still working. The disk change may still complete.", true);
        }
        return;
    }
    busy = false;
    if (operation_session != session) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] discarded op=%u after gameplay changed\n", operation_id);
        }
        return;
    }
    u8 identity[SA_ID_SIZE];
    if (!sa_identity(identity) || !same_identity(identity, operation_identity) || !sa_profile_is(operation_path) ||
        (result == SA_OK && (sa_get(wire + SA_OPERATION, 4) != operation_id ||
                            sa_get(wire + SA_SESSION, 4) != operation_session))) {
        have_listing = false;
        refresh = true;
        sa_report("The original save profile changed during the operation.", true);
        return;
    }
    if (operation_abandoned) {
        if (disk_command != SA_READ && disk_command != SA_LIST) {
            const SaStatus completion = result == SA_OK ? sa_get(wire + SA_STATUS, 4) : result;
            refresh = true;
            if (completion == SA_OK || (disk_command == SA_DELETE && completion == SA_EMPTY)) {
                sa_report("The pending disk change completed. The slot list is refreshing.", false);
            } else {
                report_status(completion);
            }
        }
        return;
    }
    if (result != SA_OK) {
        report_status(result);
        return;
    }
    const SaStatus status = sa_get(wire + (disk_command == SA_LIST ? SA_DATA : SA_STATUS), 4);
    if (status != SA_OK && !(disk_command == SA_DELETE && status == SA_EMPTY)) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] storage command=%u slot=%u result=%u\n", disk_command, operation_slot, status);
        }
        if (status == SA_EMPTY && disk_command == SA_READ && operation_slot == SA_QUICK) {
            sa_report("No Quick Save available.", true);
        } else {
            report_status(status);
        }
        refresh = true;
        return;
    }
    if (disk_command == SA_LIST) {
        ++listing_generation;
        Lib_MemCpy(rows, wire, sizeof(rows));
        Lib_MemCpy(listed_identity, identity, SA_ID_SIZE);
        Lib_MemCpy(listed_path, operation_path, sizeof(listed_path));
        have_listing = true;
        sa_ui_slots(rows, selected);
        return;
    }
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] storage command=%u slot=%u snapshot=%08x%08x elapsed_us=%u\n",
                      disk_command, operation_slot, sa_get(wire + SA_GENERATION, 4),
                      sa_get(wire + SA_GENERATION + 4, 4), sa_elapsed_us(operation_start));
    }
    if (disk_command == SA_READ) {
        if (read_confirmation) {
            bzero(&confirmed, sizeof(confirmed));
            confirmed.action = SA_UI_QUICK_LOAD;
            confirmed.slot = SA_QUICK;
            Lib_MemCpy(confirmed.expected, wire + SA_GENERATION, sizeof(confirmed.expected));
            sa_ui_confirm(NULL, wire);
            if (progress_toast) {
                sa_clear_notification();
            }
            return;
        }
        if (wire[SA_BACKUP_USED] && operation_slot == SA_QUICK) {
            sa_progress("Loading the previous valid Quick Save…");
        }
        const char* reason;
        if (operation_slot == SA_QUICK && sa_policy(play, &reason) == DEFERRED) {
            sa_ui_close();
            load_wait_until = osGetTime() + OS_SEC_TO_CYCLES(3);
            if (recomp_get_config_u32("diagnostics")) {
                recomp_printf("[Save Anywhere] op=%u Quick Load waiting: %s\n", operation_id, reason);
            }
            sa_report("Load queued. Finish the interaction or use the cancel shortcut.", true);
            return;
        }
        sa_restore_prepare(play, wire, operation_path, operation_id, session);
    } else {
        refresh = true;
        if (have_listing && same_identity(listed_identity, identity)) {
            Lib_MemCpy(rows + operation_slot * SA_NEXT_META, wire, SA_NEXT_META);
            sa_ui_slots(rows, selected);
        }
        sa_report(disk_command == SA_WRITE ?
                  (waited_to_capture ? "Checkpoint saved at a later supported frame." : "Checkpoint saved.") :
               disk_command == SA_EDIT ? "Checkpoint updated." : "Checkpoint deleted.", false);
    }
}

static void schedule_save(PlayState* play, unsigned slot, const u8* expected) {
    if (sa_restore_active() || busy || deferred) {
        sa_report("Another checkpoint operation is already in progress.", true);
        return;
    }
    const char* reason;
    const SaSafety safety = sa_policy(play, &reason);
    if (safety != SAFE_WITH_LIMITATIONS) {
        log_capture_restriction(play, reason);
    }
    if (safety == UNSUPPORTED || safety == FAILED) {
        sa_report(reason, true);
        return;
    }
    u8* path = recomp_get_save_file_path();
    const bool bound = path && copy_profile(path, defer_path) && sa_identity(defer_identity);
    if (path) {
        recomp_free(path);
    }
    if (!bound) {
        sa_report("The original file could not be identified for this save.", true);
        return;
    }
    sa_ui_close();
    waited_to_capture = safety == DEFERRED;
    if (!waited_to_capture) {
        capture(play, slot, expected);
        return;
    }
    deferred = true;
    defer_session = session;
    defer_slot = slot;
    Lib_MemCpy(defer_expected, (void*)expected, sizeof(defer_expected));
    wait_until = osGetTime() + OS_SEC_TO_CYCLES(3);
    sa_report("Save queued for a later supported frame. Press the cancel shortcut to stop it.", true);
}

static void confirm_request(Request* request, const char* question) {
    confirmed = *request;
    confirmed.listing = listing_generation;
    sa_ui_open();
    sa_ui_confirm(question, NULL);
}

static int valid_listing(void) {
    u8 identity[SA_ID_SIZE];
    return have_listing && sa_identity(identity) && same_identity(identity, listed_identity) &&
           sa_profile_is(listed_path);
}

static void handle_request(PlayState* play) {
    if (!incoming.action) {
        return;
    }
    Request request = incoming;
    incoming.action = 0;
    int accepted = request.action == SA_UI_CONFIRM;
    if (request.action == SA_UI_CLOSE || request.action == SA_UI_CANCEL) {
        const bool canceled = deferred || load_wait_until || confirmed.action || (busy && disk_command == SA_READ);
        deferred = false;
        load_wait_until = 0;
        if (busy && disk_command == SA_READ) {
            operation_abandoned = true;
        }
        confirmed.action = 0;
        sa_ui_close_confirm();
        if (request.action == SA_UI_CLOSE) {
            sa_ui_close();
            if (canceled && progress_toast) {
                sa_clear_notification();
            }
        }
        if (request.action == SA_UI_CANCEL) {
            sa_report(canceled ? "Pending checkpoint operation canceled." :
                                  "No pending checkpoint operation to cancel.", true);
        }
        return;
    }
    if (accepted) {
        request = confirmed;
        confirmed.action = 0;
        sa_ui_close_confirm();
    } else if (confirmed.action) {
        return;
    }
    if (!request.action || request.slot >= SA_SLOTS) {
        return;
    }
    if (request.action == SA_UI_REFRESH) {
        refresh = true;
        sa_ui_open();
        return;
    }
    if (request.action == SA_UI_SELECT) {
        selected = request.slot;
        return;
    }
    if (busy || load_wait_until || sa_restore_active()) {
        sa_report("Another checkpoint operation is already in progress.", true);
        return;
    }
    if (deferred) {
        sa_report("A save is queued. Cancel it before changing another slot.", true);
        return;
    }
    if (accepted && request.action == SA_UI_QUICK_LOAD &&
        (!sa_identity(wire + SA_ID) || !same_identity(wire + SA_ID, operation_identity) ||
         !sa_profile_is(operation_path) || session != operation_session)) {
        sa_report("The original save changed. Request Quick Load again.", true);
        return;
    }
    if (accepted && request.action != SA_UI_QUICK_LOAD &&
        (request.listing != listing_generation || !valid_listing())) {
        refresh = true;
        sa_report("The displayed checkpoint changed. Review the current slot and try again.", true);
        return;
    }
    if (request.invalid) {
        sa_report("Use up to 32 ASCII characters for the name and 80 for the description. Avoid angle brackets and ampersands.", true);
        return;
    }
    const unsigned slot = request.action == SA_UI_QUICK_LOAD || request.action == SA_UI_QUICK_SAVE ?
                          SA_QUICK : request.slot;
    const u8* meta = rows + slot * SA_NEXT_META;
    if (request.action != SA_UI_QUICK_LOAD && request.action != SA_UI_QUICK_SAVE && !valid_listing()) {
        refresh = true;
        sa_report("Wait for the current file's slots to finish loading.", true);
        return;
    }
    if (!accepted && request.action != SA_UI_QUICK_SAVE && request.action != SA_UI_QUICK_LOAD) {
        Lib_MemCpy(request.expected, (void*)(meta + SA_GENERATION), sizeof(request.expected));
    }
    if (request.action == SA_UI_SAVE || request.action == SA_UI_QUICK_SAVE) {
        if (request.action == SA_UI_SAVE && slot >= SA_MANUAL) {
            sa_report("Select a manual slot or use Quick Save.", true);
        } else if (request.action == SA_UI_SAVE && !accepted && sa_get(meta + SA_STATUS, 4) == SA_OK) {
            confirm_request(&request, "Replace this checkpoint?");
        } else {
            schedule_save(play, slot, request.expected);
        }
    } else if (request.action == SA_UI_LOAD || request.action == SA_UI_QUICK_LOAD) {
        if (!accepted && request.action == SA_UI_LOAD) {
            const SaStatus status = sa_get(meta + SA_STATUS, 4);
            if (status != SA_OK) {
                report_status(status);
                return;
            }
            const unsigned world = meta[SA_WORLD];
            const char* question = !(world & SA_WORLD_RECORDED) ?
                "Resume this older checkpoint? Actors rebuild from scene flags and unsaved progress is replaced." :
                world & SA_WORLD_PUZZLES_REBUILD ?
                "Resume this checkpoint? Some puzzle actors rebuild and unsaved progress is replaced." :
                world & (SA_WORLD_COMBAT_REBUILD | SA_WORLD_NPCS_REBUILD) ?
                "Resume this checkpoint? Some enemies or NPCs rebuild and unsaved progress is replaced." :
                "Resume this checkpoint? Your current unsaved progress will be replaced.";
            confirm_request(&request, question);
        } else {
            Lib_MemCpy(wire + SA_EXPECTED, request.expected, sizeof(request.expected));
            if (start_disk(SA_READ, slot)) {
                read_confirmation = request.action == SA_UI_QUICK_LOAD && !accepted &&
                                    recomp_get_config_u32("confirm_load") == 0;
                sa_progress(read_confirmation ? "Checking the Quick Save…" : "Loading checkpoint…");
            }
        }
    } else if (request.action == SA_UI_DELETE && !accepted) {
        confirm_request(&request, "Delete this checkpoint?");
    } else {
        Lib_MemCpy(wire + SA_EXPECTED, request.expected, sizeof(request.expected));
        if (request.action == SA_UI_PROTECT || request.action == SA_UI_EDIT) {
            const int protection = request.action == SA_UI_PROTECT;
            wire[SA_LOCKED] = protection ? !meta[SA_LOCKED] : meta[SA_LOCKED];
            Lib_MemCpy(wire + SA_LABEL, protection ? (void*)(meta + SA_LABEL) : request.name, SA_NAME);
            Lib_MemCpy(wire + SA_NOTE, protection ? (void*)(meta + SA_NOTE) : request.description, SA_DESCRIPTION);
            start_disk(SA_EDIT, slot);
        } else if (request.action == SA_UI_DELETE) {
            start_disk(SA_DELETE, slot);
        }
    }
}

static void handle_input(PlayState* play) {
    Input* input = CONTROLLER1(&play->state);
    const u16 held = input->cur.button;
    const u16 raw_pressed = held & ~previous_buttons;
    const u16 raw_released = previous_buttons & ~held;
    previous_buttons = held;
    const OSTime now = osGetTime();
    if (now >= next_shortcut_check) {
        shortcut_setting = recomp_get_config_u32("shortcuts");
        next_shortcut_check = now + OS_SEC_TO_CYCLES(1);
    }
    const u16 modifier = shortcut_setting == 0 ? BTN_L | BTN_Z : BTN_L | BTN_R;
    const u16 directions = BTN_DUP | BTN_DRIGHT | BTN_DDOWN | BTN_DLEFT;
    const u16 direction = held & directions;
    const bool visible = sa_ui_visible();
    const bool diagnostics = ((raw_pressed | raw_released) & (BTN_L | BTN_Z | BTN_R | directions)) &&
                             recomp_get_config_u32("diagnostics");
    if (diagnostics) {
        recomp_printf("[Save Anywhere] input held=%04x pressed=%04x released=%04x\n",
                      held, raw_pressed, raw_released);
    }
    if (visible) {
        modal_input = true;
        pending_modifier = modifier_release = 0;
        return;
    }
    if (modal_input) {
        /* Recomp reports neutral input while the modal captures it. Consume
         * buttons still down when the game sees the device again. */
        claimed_buttons |= held;
        latched_direction = direction;
        ambiguous_directions = direction && (direction & (direction - 1));
        modal_input = false;
    }
    latched_direction &= direction;
    if (!direction) {
        ambiguous_directions = false;
    }
    const bool shortcuts_enabled = shortcut_setting <= 1 && gSaveContext.gameMode == GAMEMODE_NORMAL;
    const bool paired = shortcuts_enabled && (held & modifier) == modifier;
    const u16 previous_prefix = pending_modifier;
    pending_modifier = 0;
    input->rel.button |= modifier_release;
    modifier_release = 0;
    if (paired) {
        claimed_buttons |= modifier | direction;
        if (direction && !ambiguous_directions) {
            if (direction & (direction - 1)) {
                ambiguous_directions = true;
                sa_report("Use one D-pad direction per shortcut.", true);
            } else if (!latched_direction) {
                latched_direction = direction;
                const SaAction action = direction == BTN_DUP ? SA_UI_REFRESH : direction == BTN_DRIGHT ? SA_UI_QUICK_SAVE :
                                        direction == BTN_DDOWN ? SA_UI_QUICK_LOAD : SA_UI_CANCEL;
                if (diagnostics) {
                    recomp_printf("[Save Anywhere] shortcut direction=%04x action=%u\n", direction, action);
                }
                sa_request(action, selected, NULL, NULL);
            }
        }
    } else {
        /* Reserve the first modifier for one sample. SDL can deliver the
         * two modifier edges in consecutive game samples. A solitary tap
         * still reaches the game with one press and one release. */
        if (previous_prefix) {
            input->cur.button |= previous_prefix;
            input->press.button |= previous_prefix;
            modifier_release = previous_prefix & ~held;
            input->rel.button &= ~modifier_release;
        }
        if (shortcuts_enabled) {
            pending_modifier = raw_pressed & modifier & ~claimed_buttons;
        }
    }
    const u16 consumed = claimed_buttons | pending_modifier;
    input->press.button &= ~consumed;
    input->cur.button &= ~consumed;
    input->rel.button &= ~consumed;
    claimed_buttons &= held;
}

RECOMP_CALLBACK("*", recomp_on_init)
void sa_start(void) {
    sa_ui_init();
    sa_put(wire + SA_PROTOCOL, 4, SA_PROTOCOL_MAGIC);
    storage_ready = save_anywhere_storage(SA_HANDSHAKE, NULL, wire) == SA_OK;
    if (!storage_ready) {
        sa_report("The Save Anywhere NRM and storage library must come from the same package.", true);
    }
}

static void expire_deferred(void) {
    if (!deferred) {
        return;
    }
    const SaDeferredDecision decision = sa_deferred_decision(osGetTime(), wait_until, session, defer_session, true, false);
    if (decision == SA_DEFER_EXPIRED || decision == SA_DEFER_STALE) {
        deferred = false;
        sa_report(decision == SA_DEFER_EXPIRED ? "The queued save expired. Save again when gameplay is ready." :
                                               "The queued save was canceled because gameplay changed.", true);
    }
}

RECOMP_CALLBACK("*", recomp_after_play_init)
void sa_note_play_init(PlayState* play) {
    if (gSaveContext.gameMode == GAMEMODE_NORMAL && recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] gameplay initialized scene=%d room=%d form=%d\n",
                      play->sceneId, play->roomCtx.curRoom.num, gSaveContext.save.playerForm);
    }
}

RECOMP_CALLBACK("*", recomp_on_play_main)
void sa_main(PlayState* play) {
    if (toast_until && osGetTime() >= toast_until) {
        sa_clear_notification();
    }
    handle_input(play);
    if (incoming.action == SA_UI_CANCEL && sa_restore_cancel()) {
        incoming.action = 0;
    }
    sa_restore_frame(play, session);
    if (sa_restore_active()) {
        if (incoming.action == SA_UI_RETRY_RECOVERY || incoming.action == SA_UI_RETURN_TITLE) {
            sa_restore_recover(play, session, incoming.action == SA_UI_RETURN_TITLE);
        } else if (incoming.action) {
            sa_report("A checkpoint restore is in progress.", true);
        }
        incoming.action = 0;
        return;
    }
    expire_deferred();
    handle_request(play);
    update_listing();
    if (sa_ui_visible() && !busy && !confirmed.action) {
        const char* reason;
        sa_policy(play, &reason);
        if (reason != safety_text) {
            safety_text = reason;
            sa_ui_status(reason);
        }
    }

}

RECOMP_CALLBACK("*", recomp_on_play_update)
void sa_before_update(PlayState* play) {
    if (sa_restore_active()) {
        manager_timer_hold = 0;
    } else if (sa_ui_visible() && play->pauseCtx.state == 0 && play->msgCtx.msgMode == MSGMODE_NONE &&
               !manager_timer_hold) {
        manager_timer_hold = osGetTime();
    } else if (!sa_ui_visible() && manager_timer_hold) {
        const OSTime delay = osGetTime() - manager_timer_hold;
        for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
            if (gSaveContext.bottleTimerStates[i] == BOTTLE_TIMER_STATE_COUNTING) {
                gSaveContext.bottleTimerPausedOsTimes[i] += delay;
            }
        }
        manager_timer_hold = 0;
    }
    if (sa_ui_visible() || sa_restore_active()) {
        const bool simulate = sa_restore_simulating(play);
        frame_advance_before = play->frameAdvCtx;
        controller_before = *CONTROLLER1(&play->state);
        debug_controller_before = play->state.input[1];
        bzero(CONTROLLER1(&play->state), sizeof(Input));
        bzero(&play->state.input[1], sizeof(Input));
        play->frameAdvCtx.enabled = !simulate;
        frame_suspended = true;
        if (!simulate) {
            for (unsigned i = 0; i < NUM_CAMS; ++i) {
                Camera* camera = play->cameraPtrs[i];
                held_cameras[i] = camera;
                if (camera) {
                    camera_status[i] = camera->status;
                    camera->status = CAM_STATUS_CUT;
                }
            }
        }
    }
}

RECOMP_CALLBACK("*", recomp_after_play_update)
void sa_after_update(PlayState* play) {
    if (frame_suspended) {
        play->frameAdvCtx = frame_advance_before;
        *CONTROLLER1(&play->state) = controller_before;
        play->state.input[1] = debug_controller_before;
        frame_suspended = false;
        for (unsigned i = 0; i < NUM_CAMS; ++i) {
            if (held_cameras[i] && held_cameras[i] == play->cameraPtrs[i]) {
                held_cameras[i]->status = camera_status[i];
            }
            held_cameras[i] = NULL;
        }
    }
    // Keep autosave blocked through the end of the last controlled update.
    sa_restore_protect_autosave(play);
    sa_restore_after_update(play);
    if (!sa_restore_active()) {
        poll_disk(play);
    }
    // A disk completion can itself start a restore in this callback.
    sa_restore_protect_autosave(play);
    expire_deferred();
    if (load_wait_until) {
        u8 identity[SA_ID_SIZE];
        const char* reason;
        if (osGetTime() >= load_wait_until) {
            load_wait_until = 0;
            sa_report("The queued load expired. Try again when gameplay is ready.", true);
        } else if (session != operation_session || !sa_identity(identity) ||
                   !same_identity(identity, operation_identity) || !sa_profile_is(operation_path)) {
            load_wait_until = 0;
            sa_report("Load canceled because the original save changed.", true);
        } else if (sa_policy(play, &reason) != DEFERRED) {
            load_wait_until = 0;
            sa_restore_prepare(play, wire, operation_path, operation_id, session);
            sa_restore_protect_autosave(play);
        }
        return;
    }
    if (sa_restore_active() || busy || sa_ui_visible()) {
        return;
    }
    if (deferred) {
        const char* reason;
        const bool ready = sa_policy(play, &reason) == SAFE_WITH_LIMITATIONS;
        const SaDeferredDecision decision = sa_deferred_decision(osGetTime(), wait_until, session, defer_session, false, ready);
        if (decision == SA_DEFER_CAPTURE) {
            deferred = false;
            u8 identity[SA_ID_SIZE];
            if (sa_identity(identity) && same_identity(identity, defer_identity) && sa_profile_is(defer_path)) {
                capture(play, defer_slot, defer_expected);
            } else {
                sa_report("Save canceled because the original file changed while waiting.", true);
            }
        } else if (decision != SA_DEFER_WAIT) {
            expire_deferred();
        } else {
            waited_to_capture = true;
        }
        return;
    }
    // Read automatic-save configuration at an interval, outside the ordinary save path.
    const OSTime now = osGetTime();
    if (now >= next_auto) {
        const unsigned slots = recomp_get_config_u32("autosaves");
        const unsigned interval = recomp_get_config_u32("auto_interval");
        next_auto = now + (OSTime)OS_CPU_COUNTER * (slots ? MAX(60, MIN(interval, 900)) : 5);
        const char* reason;
        if (slots > 0 && slots <= SA_SLOTS - SA_AUTO && sa_policy(play, &reason) == SAFE_WITH_LIMITATIONS) {
            const u8 expected[8] = { 0 };
            waited_to_capture = false;
            capture(play, SA_AUTO + next_auto_slot % slots, expected);
            next_auto_slot++;
        }
    }
}

RECOMP_HOOK("Play_Destroy")
void sa_on_destroy(GameState* state) {
    ++session;
    sa_restore_destroy(state, session);
    const bool canceled = deferred || load_wait_until || (busy && disk_command == SA_READ);
    if (canceled && recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] The pending checkpoint operation was canceled because the scene changed.\n");
    }
    deferred = false;
    load_wait_until = 0;
    pending_modifier = modifier_release = 0;
    manager_timer_hold = 0;
    incoming.action = 0;
    confirmed.action = 0;
    have_listing = false;
    refresh = false;
    sa_ui_close_confirm();
    if (!sa_restore_active()) {
        sa_ui_close();
        sa_clear_notification();
    }
}
