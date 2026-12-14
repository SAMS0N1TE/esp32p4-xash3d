#include "deathmatch_esp32.h"

#include "common.h"
#include "server.h"
#include "esp_log.h"

static const char *const tag = "xash_deathmatch";
static const char bot_name[] = "LakeShark Bot";
static bool practice_enabled;

static struct {
    int spawn_count;
    int user_id;
    bool join_attempted;
    bool moved;
    unsigned command_number;
    double next_decision;
    double next_turn;
    vec3_t spawn_origin;
    vec3_t angles;
    float forward;
    bool target_visible;
} practice;

void xash_deathmatch_set_practice(bool enabled)
{
    practice_enabled = enabled;
}

static bool join_bot(sv_client_t *client)
{
    sv_client_t *previous_client = sv.current_client;
    edict_t *bot;

    if (client->state == cs_connected && FBitSet(client->flags, FCL_FAKECLIENT) &&
        !Q_strcmp(client->name, bot_name)) {
        // A map transition keeps the fake connection but clears its player edict.
        bot = client->edict;
        client->state = cs_spawned;
        sv.current_client = client;
    } else if (client->state == cs_free) {
        bot = SV_FakeConnect(bot_name);
    } else {
        return false;
    }
    if (!bot || SV_ClientFromEdict(bot, true) != client) {
        sv.current_client = previous_client;
        return false;
    }

    char reject[128] = {0};
    practice.join_attempted = true;
    if (!svgame.dllFuncs.pfnClientConnect(bot, client->name, "loopback", reject)) {
        // The normal disconnect callback expects a player that has entered the game.
        SV_DropClient(client, true);
        sv.current_client = previous_client;
        ESP_LOGW(tag, "Practice opponent rejected: %s", reject);
        return false;
    }

    SV_InitEdict(bot);
    bot->v.netname = SV_MakeString(client->name);
    bot->v.colormap = NUM_FOR_EDICT(bot);
    bot->v.flags = FL_CLIENT | FL_FAKECLIENT;
    float previous_time = svgame.globals->time;
    svgame.globals->time = sv.time;
    svgame.dllFuncs.pfnClientPutInServer(bot);
    // The stock player Spawn callback preserves FL_PROXY only.
    SetBits(bot->v.flags, FL_FAKECLIENT);
    svgame.globals->time = previous_time;
    sv.current_client = previous_client;
    SetBits(client->flags, FCL_RESEND_USERINFO);
    client->connecttime = client->ignorecmdtime = client->cmdtime = 0.0;
    client->pViewEntity = NULL;

    practice.user_id = client->userid;
    VectorCopy(bot->v.origin, practice.spawn_origin);
    VectorCopy(bot->v.v_angle, practice.angles);
    practice.next_turn = sv.time + 0.8;
    ESP_LOGI(tag, "Practice opponent ready: name=\"%s\" identity=%s slot=%d",
             client->name, SV_GetClientIDString(client), NUM_FOR_EDICT(bot));
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    Cbuf_AddText("status\n");
#endif
    return true;
}

static void choose_movement(edict_t *bot, edict_t *player)
{
    vec3_t eye, target, delta;
    VectorAdd(bot->v.origin, bot->v.view_ofs, eye);
    VectorAdd(player->v.origin, player->v.view_ofs, target);
    VectorSubtract(target, eye, delta);

    practice.next_decision = sv.time + 0.15;
    practice.target_visible = false;
    if (player->v.deadflag == DEAD_NO && DotProduct(delta, delta) < 1024.0f * 1024.0f) {
        trace_t trace = SV_Move(eye, vec3_origin, vec3_origin, target, MOVE_NORMAL, bot, false);
        if (trace.ent == player || trace.fraction == 1.0f) {
            float distance = sqrtf(delta[0] * delta[0] + delta[1] * delta[1]);
            practice.angles[YAW] = (float)RAD2DEG(atan2f(delta[1], delta[0]));
            practice.angles[PITCH] = (float)RAD2DEG(-atan2f(delta[2], distance));
            practice.forward = distance > 220.0f ? 180.0f : 0.0f;
            practice.target_visible = true;
            return;
        }
    }

    if (sv.time >= practice.next_turn) {
        practice.angles[YAW] = anglemod(practice.angles[YAW] + 113.0f);
        practice.next_turn = sv.time + 0.8;
    }
    practice.angles[PITCH] = 0.0f;
    practice.forward = 210.0f;
}

static void move_bot(sv_client_t *client, edict_t *player)
{
    edict_t *bot = client->edict;
    usercmd_t command = {0};
    command.msec = (byte)bound(1, (int)(sv.frametime * 1000.0 + 0.5), 100);
    if (bot->v.deadflag == DEAD_NO) {
        if (sv.time >= practice.next_decision)
            choose_movement(bot, player);
        command.forwardmove = practice.forward;
        if (practice.target_visible) {
            command.sidemove = ((int)sv.time & 1) ? 100.0f : -100.0f;
            // The stock pistol needs a released trigger between shots.
            if (((int)(sv.time * 8.0) & 1) == 0)
                command.buttons = IN_ATTACK;
        } else if (sv.time + 0.12 >= practice.next_turn) {
            command.buttons = IN_JUMP;
        }
    } else if (bot->v.deadflag == DEAD_RESPAWNABLE) {
        command.buttons = IN_ATTACK;
    }
    VectorCopy(practice.angles, command.viewangles);

    sv_client_t *previous_client = sv.current_client;
    float previous_time = svgame.globals->time;
    float previous_frametime = svgame.globals->frametime;
    sv.current_client = client;
    client->timebase = sv.time - command.msec * 0.001;
    SV_RunCmd(client, &command, (int)(practice.command_number++ & 0x7fffffffU));
    client->lastcmd = command;
    SetBits(bot->v.flags, FL_FAKECLIENT);
    sv.current_client = previous_client;
    svgame.globals->time = previous_time;
    svgame.globals->frametime = previous_frametime;

    if (!practice.moved) {
        float dx = bot->v.origin[0] - practice.spawn_origin[0];
        float dy = bot->v.origin[1] - practice.spawn_origin[1];
        if (dx * dx + dy * dy >= 64.0f) {
            practice.moved = true;
            ESP_LOGI(tag, "Practice opponent moved: slot=%d distance=%.1f",
                     NUM_FOR_EDICT(bot), sqrtf(dx * dx + dy * dy));
        }
    }
}

void xash_deathmatch_frame(void)
{
    if (!practice_enabled || sv.state != ss_active || !sv.simulating ||
        sv.frametime <= 0.0 || svs.maxclients != 2 || !svgame.globals->deathmatch)
        return;

    sv_client_t *player = &svs.clients[0];
    sv_client_t *bot = &svs.clients[1];
    if (player->state != cs_spawned || !player->edict ||
        FBitSet(player->flags, FCL_FAKECLIENT) || !NET_IsLocalAddress(player->netchan.remote_address))
        return;

    if (practice.spawn_count != svs.spawncount) {
        memset(&practice, 0, sizeof(practice));
        practice.spawn_count = svs.spawncount;
    }
    if (!practice.join_attempted && !join_bot(bot))
        return;
    if (bot->state == cs_spawned && bot->edict && bot->userid == practice.user_id &&
        FBitSet(bot->flags, FCL_FAKECLIENT))
        move_bot(bot, player->edict);
}
