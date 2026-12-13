// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "global.h"
#include "modding.h"
#include "recompconfig.h"
#include "recomputils.h"
#include "overlays/gamestates/ovl_file_choose/z_file_select.h"

static bool reported_scene;
static bool reported_movement;
static Vec3f initial_position;
static u32 last_file_state;
static OSTime frame_start;
static u32 frame_interval;
static bool sample_gameplay;
static u8 message_mode;

static void report_native_image(const Save* save) {
    const u8* bytes = (const u8*)save;
    const char hex[] = "0123456789abcdef";
    for (unsigned offset = 0; offset < sizeof(*save); offset += 64) {
        char chunk[129];
        const unsigned length = MIN(64, sizeof(*save) - offset);
        for (unsigned i = 0; i < length; ++i) {
            chunk[i * 2] = hex[bytes[offset + i] >> 4];
            chunk[i * 2 + 1] = hex[bytes[offset + i] & 15];
        }
        chunk[length * 2] = '\0';
        recomp_printf("[Save Anywhere native observer] opened bytes=%04x:%s\n", offset, chunk);
    }
}

static u32 elapsed_us(OSTime before, OSTime after) {
    const OSTime ticks = after - before;
    const u32 value = ticks > 0xffffffffu ? 0xffffffffu : (u32)ticks;
    return (value / 3000u) * 64u + (value % 3000u) * 64u / 3000u;
}

RECOMP_CALLBACK("*", recomp_on_play_main)
void sa_observe_frame_start(PlayState* play) {
    if (recomp_get_config_u32("frame_timings")) {
        const OSTime now = osGetTime();
        frame_interval = frame_start ? elapsed_us(frame_start, now) : 0;
        frame_start = now;
    }
}

RECOMP_CALLBACK("*", recomp_after_play_update)
void sa_observe_frame_end(PlayState* play) {
    if (frame_interval) {
        const u32 elapsed = elapsed_us(frame_start, osGetTime());
        recomp_printf("[Save Anywhere native observer] frame interval_us=%u update_us=%u\n", frame_interval, elapsed);
    }
}

RECOMP_HOOK("FileSelect_Main")
void sa_observe_file_menu(GameState* state) {
    const FileSelectState* file = (const FileSelectState*)state;
    const unsigned occupied = (file->newf[0][0] == 'Z') | ((file->newf[1][0] == 'Z') << 1);
    const u32 status = (file->menuMode << 16) | (file->configMode << 8) | (file->selectMode << 5) |
                       ((file->buttonIndex & 7) << 2) | occupied;
    if (status != last_file_state) {
        last_file_state = status;
        recomp_printf("[Save Anywhere native observer] selector menu=%d config=%d select=%d button=%d occupied=%u\n",
                      file->menuMode, file->configMode, file->selectMode, file->buttonIndex, occupied);
    }
}

RECOMP_HOOK_RETURN("Sram_OpenSave")
void sa_observe_stock_file(void) {
    const SaveInfo* info = &gSaveContext.save.saveInfo;
    u32 identity = 2166136261u;
    for (unsigned i = 0; i < sizeof(info->playerData.playerName); ++i) {
        identity = (identity ^ (u8)info->playerData.playerName[i]) * 16777619u;
    }
    for (unsigned i = 0; i < sizeof(info->lotteryCodes); ++i) {
        identity = (identity ^ ((const u8*)info->lotteryCodes)[i]) * 16777619u;
    }
    for (unsigned i = 0; i < sizeof(info->spiderHouseMaskOrder); ++i) {
        identity = (identity ^ info->spiderHouseMaskOrder[i]) * 16777619u;
    }
    for (unsigned i = 0; i < sizeof(info->bomberCode); ++i) {
        identity = (identity ^ info->bomberCode[i]) * 16777619u;
    }
    recomp_printf("[Save Anywhere native observer] opened file=%u entrance=%04x first_cycle=%u day=%d cutscene=%04x\n",
                  gSaveContext.fileNum, gSaveContext.save.entrance & 0xffff, gSaveContext.save.isFirstCycle,
                  gSaveContext.save.day, gSaveContext.nextCutsceneIndex);
    recomp_printf("[Save Anywhere native observer] identity file=%u code=%08x\n", gSaveContext.fileNum, identity);
    if (recomp_get_config_u32("gameplay_samples")) {
        report_native_image(&gSaveContext.save);
    }
}

RECOMP_CALLBACK("*", recomp_after_play_init)
void sa_observe_stock_scene(PlayState* play) {
    sample_gameplay = recomp_get_config_u32("gameplay_samples") != 0;
    message_mode = MSGMODE_NONE;
    frame_start = 0;
    frame_interval = 0;
    reported_scene = false;
    reported_movement = false;
    recomp_printf("[Save Anywhere native observer] initialized scene=%d day=%d cutscene=%04x\n",
                  play->sceneId, gSaveContext.save.day, gSaveContext.save.cutsceneIndex);
}

RECOMP_CALLBACK("*", recomp_after_play_update)
void sa_observe_position(PlayState* play) {
    if (!sample_gameplay) {
        return;
    }
    if (play->msgCtx.msgMode != message_mode) {
        message_mode = play->msgCtx.msgMode;
        if (message_mode == MSGMODE_OCARINA_PLAYING) {
            recomp_printf("[Save Anywhere native observer] ocarina ready\n");
        }
    }
    const Player* player = GET_PLAYER(play);
    if (!player || player->actor.init || gSaveContext.gameMode != GAMEMODE_NORMAL ||
        !play->state.running || play->pauseCtx.state != 0 || play->roomCtx.status != 0 ||
        play->transitionTrigger != TRANS_TRIGGER_OFF || play->transitionMode != TRANS_MODE_OFF ||
        player->csAction != PLAYER_CSACTION_NONE || play->msgCtx.msgMode != MSGMODE_NONE) {
        return;
    }
    const SavePlayerData* data = &gSaveContext.save.saveInfo.playerData;
    const Vec3f* point = &player->actor.world.pos;
    recomp_printf("[Save Anywhere native observer] sample scene=%d room=%d day=%d clock=%u frame=%u "
                  "position_mm=%d,%d,%d health=%d magic=%d rupees=%d form=%u\n",
                  play->sceneId, play->roomCtx.curRoom.num, gSaveContext.save.day, gSaveContext.save.time,
                  play->gameplayFrames, (s32)(point->x * 1000.0f), (s32)(point->y * 1000.0f),
                  (s32)(point->z * 1000.0f), data->health, data->magic, data->rupees, player->transformation);
}

RECOMP_CALLBACK("*", recomp_after_autosave)
void sa_observe_autosave(PlayState* play) {
    if (sample_gameplay) {
        recomp_printf("[Save Anywhere native observer] autosave scene=%d file=%u clock=%u\n",
                      play->sceneId, gSaveContext.fileNum, gSaveContext.save.time);
    }
}

RECOMP_CALLBACK("*", recomp_after_owl_save)
void sa_observe_owl_save(void* owl, PlayState* play) {
    if (sample_gameplay) {
        recomp_printf("[Save Anywhere native observer] owl save scene=%d file=%u\n",
                      play->sceneId, gSaveContext.fileNum);
    }
}

RECOMP_CALLBACK("*", recomp_on_play_main)
void sa_observe_stock_game(PlayState* play) {
    const Player* player = GET_PLAYER(play);
    if (!player || player->actor.init || gSaveContext.gameMode != GAMEMODE_NORMAL ||
        player->csAction != PLAYER_CSACTION_NONE || Play_InCsMode(play) ||
        play->msgCtx.msgMode != MSGMODE_NONE || play->sramCtx.status ||
        play->transitionTrigger != TRANS_TRIGGER_OFF || play->transitionMode != TRANS_MODE_OFF ||
        play->roomCtx.status != 0) {
        return;
    }
    if (!reported_scene) {
        reported_scene = true;
        initial_position = player->actor.world.pos;
        recomp_printf("[Save Anywhere native observer] playable scene=%d day=%d clock=%u\n",
                      play->sceneId, gSaveContext.save.day, gSaveContext.save.time);
    } else if (!reported_movement &&
               (fabsf(initial_position.x - player->actor.world.pos.x) > 2.0f ||
                fabsf(initial_position.z - player->actor.world.pos.z) > 2.0f)) {
        reported_movement = true;
        recomp_printf("[Save Anywhere native observer] movement scene=%d\n", play->sceneId);
    }
}
