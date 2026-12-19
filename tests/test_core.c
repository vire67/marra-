#include "../core.h"
#include <stdio.h>
#include <string.h>

static int passed = 0, failed = 0;
#define CHECK(cond, name) do { if (cond) passed++; else { failed++; printf("FAIL: %s\n", name); } } while (0)

static EgSession sess(const char *ep_name, EgFlow flow, int discord) {
    EgSession s; memset(&s, 0, sizeof s);
    strcpy(s.endpoint_id, "{0.0.0.00000000}.{aaaa}");
    strcpy(s.session_id, "{11111111-2222-3333-4444-555555555555}|\\Device\\x%b");
    strcpy(s.endpoint_name, ep_name);
    strcpy(s.process_name, discord ? "Discord.exe" : "game.exe");
    s.pid = 3012; s.flow = flow; s.is_discord = discord; s.state = 1; s.volume = 1.0f;
    eg_classify_endpoint(ep_name, &s.channel, &s.vkind);
    return s;
}

int main(void) {
    EgChannel ch; EgVirtualKind vk;
    eg_classify_endpoint("SteelSeries Sonar - Microphone (SteelSeries Sonar Virtual Audio Device)", &ch, &vk);
    CHECK(ch == EG_CH_MICROPHONE && vk == EG_VK_SONAR, "sonar mic");
    eg_classify_endpoint("SteelSeries Sonar - Chat", &ch, &vk);  CHECK(ch == EG_CH_CHAT, "sonar chat");
    eg_classify_endpoint("SteelSeries Sonar - Media", &ch, &vk); CHECK(ch == EG_CH_MEDIA, "sonar media");
    eg_classify_endpoint("SteelSeries Sonar - Gaming", &ch, &vk); CHECK(ch == EG_CH_GAME, "sonar gaming");
    eg_classify_endpoint("SteelSeries Sonar - Aux", &ch, &vk);   CHECK(ch == EG_CH_AUX, "sonar aux");
    eg_classify_endpoint("SteelSeries Sonar - Stream", &ch, &vk); CHECK(ch == EG_CH_STREAM, "sonar stream");
    eg_classify_endpoint("Voicemeeter Input (VB-Audio Voicemeeter VAIO)", &ch, &vk);
    CHECK(vk == EG_VK_VOICEMEETER, "voicemeeter");
    eg_classify_endpoint("Wave Link Stream (Elgato Wave Link)", &ch, &vk);
    CHECK(vk == EG_VK_WAVELINK, "wave link");
    eg_classify_endpoint("CABLE Input (VB-Audio Virtual Cable)", &ch, &vk);
    CHECK(vk == EG_VK_CABLE, "virtual cable");
    eg_classify_endpoint("Speakers (FiiO K11)", &ch, &vk);
    CHECK(ch == EG_CH_NONE && vk == EG_VK_NONE, "fiio plain");
    eg_classify_endpoint("", &ch, &vk); CHECK(ch == EG_CH_NONE && vk == EG_VK_NONE, "empty name");
    eg_classify_endpoint(NULL, &ch, &vk); CHECK(ch == EG_CH_NONE, "null name");

    CHECK(eg_is_discord_process("Discord.exe", "C:\\Users\\x\\AppData\\Local\\Discord\\app-1.0\\Discord.exe"), "discord path");
    CHECK(eg_is_discord_process("DiscordPTB.exe", "C:\\Users\\x\\AppData\\Local\\DiscordPTB\\app\\DiscordPTB.exe"), "discord ptb");
    CHECK(!eg_is_discord_process("Discord.exe", "C:\\Games\\evil\\Discord.exe"), "impostor rename rejected");
    CHECK(!eg_is_discord_process("notdiscord.exe", "C:\\Discord\\notdiscord.exe"), "wrong exe name");
    CHECK(eg_is_discord_process("Discord.exe", NULL), "name-only fallback");
    CHECK(eg_is_discord_process("DiscordCanary.exe", ""), "canary name-only");

    EgSession mic = sess("SteelSeries Sonar - Microphone", EG_FLOW_RENDER, 1);
    CHECK(eg_session_verdict(&mic) == EG_VERDICT_ECHO_PATH, "verdict echo path");
    CHECK(eg_is_safe_mute_target(&mic), "mic render safe target");
    CHECK(eg_plan_action(&mic, EG_MODE_AUTO, 1) == 1, "auto mutes echo path");
    CHECK(eg_plan_action(&mic, EG_MODE_ASSISTED, 1) == 2, "assisted asks");
    CHECK(eg_plan_action(&mic, EG_MODE_DIAGNOSE, 1) == 0, "diagnose never");
    CHECK(eg_plan_action(&mic, EG_MODE_AUTO, 0) == 0, "protection off never");
    EgSession mic_muted = mic; mic_muted.is_muted = 1;
    CHECK(eg_plan_action(&mic_muted, EG_MODE_AUTO, 1) == 0, "already muted skip");

    /* Invariants: never mute these, in any mode. */
    const char *never_names[] = {
        "SteelSeries Sonar - Chat", "SteelSeries Sonar - Game",
        "SteelSeries Sonar - Media", "SteelSeries Sonar - Aux",
        "Speakers (FiiO K11)"
    };
    for (int i = 0; i < 5; i++) {
        EgSession s = sess(never_names[i], EG_FLOW_RENDER, 1);
        CHECK(!eg_is_safe_mute_target(&s), "never-mute channel gate");
        CHECK(eg_plan_action(&s, EG_MODE_AUTO, 1) == 0, "never-mute auto");
        CHECK(eg_plan_action(&s, EG_MODE_ASSISTED, 1) == 0, "never-mute assisted");
    }
    EgSession capture = sess("SteelSeries Sonar - Microphone", EG_FLOW_CAPTURE, 1);
    CHECK(!eg_is_safe_mute_target(&capture), "capture never");
    CHECK(eg_plan_action(&capture, EG_MODE_AUTO, 1) == 0, "capture plan never");
    CHECK(eg_session_verdict(&capture) == EG_VERDICT_MIC_INPUT, "capture verdict");
    EgSession other = sess("SteelSeries Sonar - Microphone", EG_FLOW_RENDER, 0);
    CHECK(!eg_is_safe_mute_target(&other), "non-discord never");
    EgSession nopid = mic; nopid.pid = 0;
    CHECK(!eg_is_safe_mute_target(&nopid), "pid 0 never");
    EgSession nosid = mic; nosid.session_id[0] = 0;
    CHECK(!eg_is_safe_mute_target(&nosid), "empty session id never");

    EgSession media = sess("SteelSeries Sonar - Media", EG_FLOW_RENDER, 1);
    CHECK(eg_session_verdict(&media) == EG_VERDICT_MEDIA, "media labeled media not voice");
    EgSession chat = sess("SteelSeries Sonar - Chat", EG_FLOW_RENDER, 1);
    CHECK(eg_session_verdict(&chat) == EG_VERDICT_VOICE_ROOM, "chat is voice room");
    EgSession stream = sess("SteelSeries Sonar - Stream", EG_FLOW_RENDER, 1);
    CHECK(eg_session_verdict(&stream) == EG_VERDICT_POSSIBLE_ECHO, "stream possible echo");
    CHECK(eg_plan_action(&stream, EG_MODE_AUTO, 1) == 0, "stream never auto");
    CHECK(eg_plan_action(&stream, EG_MODE_ASSISTED, 1) == 2, "stream assisted asks");

    /* Session-id collision across endpoints: only mic-render planned. */
    EgSession trio[3];
    trio[0] = sess("SteelSeries Sonar - Chat", EG_FLOW_RENDER, 1);
    trio[1] = sess("SteelSeries Sonar - Microphone", EG_FLOW_CAPTURE, 1);
    trio[2] = sess("SteelSeries Sonar - Microphone", EG_FLOW_RENDER, 1);
    strcpy(trio[0].endpoint_id, "ep-chat"); strcpy(trio[1].endpoint_id, "ep-cap"); strcpy(trio[2].endpoint_id, "ep-mic");
    /* same session_id + pid on all three (collision) */
    int planned = 0, planned_idx = -1;
    for (int i = 0; i < 3; i++) if (eg_plan_action(&trio[i], EG_MODE_AUTO, 1) == 1) { planned++; planned_idx = i; }
    CHECK(planned == 1 && planned_idx == 2, "collision: only mic render planned");
    CHECK(eg_triple_match("ep-mic", trio[2].session_id, 3012, "ep-mic", trio[2].session_id, 3012), "triple match");
    CHECK(!eg_triple_match("ep-chat", trio[0].session_id, 3012, "ep-mic", trio[2].session_id, 3012), "triple endpoint differs");
    CHECK(!eg_triple_match("ep-mic", trio[2].session_id, 999, "ep-mic", trio[2].session_id, 3012), "triple pid differs");

    /* Self-watch heuristic */
    EgSession sw[3];
    sw[0] = sess("SteelSeries Sonar - Chat", EG_FLOW_RENDER, 1);
    sw[1] = sess("SteelSeries Sonar - Media", EG_FLOW_RENDER, 1);
    sw[2] = sess("SteelSeries Sonar - Microphone", EG_FLOW_RENDER, 1);
    CHECK(eg_selfwatch_channel_count(sw, 3) == 2, "selfwatch chat+media = 2 warn");
    sw[1].state = 0;
    CHECK(eg_selfwatch_channel_count(sw, 3) == 1, "inactive media not counted");
    EgSession only_chat[1] = { sess("SteelSeries Sonar - Chat", EG_FLOW_RENDER, 1) };
    CHECK(eg_selfwatch_channel_count(only_chat, 1) == 1, "chat only no warn");

    /* Journal round-trip + malformed */
    EgJournalEntry e; memset(&e, 0, sizeof e);
    e.pid = 3012; e.original_muted = 0;
    strcpy(e.endpoint_id, "{0.0.0.00000000}.{aaaa}");
    strcpy(e.session_id, "{1111}|\\Device\\x%b");
    char buf[1400];
    int n = eg_journal_format(&e, buf, sizeof buf);
    CHECK(n > 0, "journal format");
    EgJournalEntry back;
    CHECK(eg_journal_parse(buf, &back) == 1, "journal parse");
    CHECK(back.pid == 3012 && back.original_muted == 0
          && strcmp(back.endpoint_id, e.endpoint_id) == 0
          && strcmp(back.session_id, e.session_id) == 0, "journal round-trip values");
    CHECK(eg_journal_parse("", &back) == 0, "journal empty rejected");
    CHECK(eg_journal_parse("garbage\n", &back) == 0, "journal garbage rejected");
    CHECK(eg_journal_parse("v1\t0\t0\tep\tsid\n", &back) == 0, "journal pid0 rejected");
    CHECK(eg_journal_parse("v2\t5\t0\tep\tsid\n", &back) == 0, "journal bad version rejected");
    CHECK(eg_journal_parse("v1\t5\t2\tep\tsid\n", &back) == 0, "journal bad muted rejected");

    printf("%d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
