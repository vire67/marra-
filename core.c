#include "core.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

static void lower_copy(char *dst, int dst_size, const char *src) {
    int i = 0;
    if (!src) src = "";
    while (src[i] && i < dst_size - 1) {
        dst[i] = (char)tolower((unsigned char)src[i]);
        i++;
    }
    dst[i] = 0;
}
static int has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

void eg_classify_endpoint(const char *friendly_name, EgChannel *ch, EgVirtualKind *vk) {
    char n[512];
    lower_copy(n, sizeof n, friendly_name);
    *ch = EG_CH_NONE; *vk = EG_VK_NONE;
    if (!n[0]) return;
    if (has(n, "sonar") || has(n, "steelseries")) {
        *vk = EG_VK_SONAR;
        /* Order matters: microphone/stream before generic words. */
        if (has(n, "microphone") || has(n, " mic")) *ch = EG_CH_MICROPHONE;
        else if (has(n, "stream")) *ch = EG_CH_STREAM;
        else if (has(n, "chat")) *ch = EG_CH_CHAT;
        else if (has(n, "media")) *ch = EG_CH_MEDIA;
        else if (has(n, "aux")) *ch = EG_CH_AUX;
        else if (has(n, "game") || has(n, "gaming")) *ch = EG_CH_GAME;
        return;
    }
    if (has(n, "voicemeeter") || has(n, "vb-audio") || has(n, "vb audio")) {
        *vk = has(n, "cable") ? EG_VK_CABLE : EG_VK_VOICEMEETER;
        return;
    }
    if (has(n, "wave link") || has(n, "wavelink") || has(n, "elgato")) { *vk = EG_VK_WAVELINK; return; }
    if (has(n, "virtual cable") || has(n, "cable input") || has(n, "cable output")) { *vk = EG_VK_CABLE; return; }
    if (has(n, "virtual")) { *vk = EG_VK_OTHER_VIRTUAL; return; }
}

int eg_is_discord_process(const char *process_name, const char *process_path) {
    static const char *names[] = { "discord", "discordptb", "discordcanary", "discorddevelopment" };
    char n[128];
    lower_copy(n, sizeof n, process_name);
    /* basename */
    char *slash = strrchr(n, '\\');
    if (!slash) slash = strrchr(n, '/');
    const char *base = slash ? slash + 1 : n;
    char b[128];
    lower_copy(b, sizeof b, base);
    int len = (int)strlen(b);
    if (len > 4 && strcmp(b + len - 4, ".exe") == 0) b[len - 4] = 0;
    int ok = 0;
    for (int i = 0; i < 4; i++) if (strcmp(b, names[i]) == 0) ok = 1;
    if (!ok) return 0;
    if (!process_path || !process_path[0]) return 1; /* name-only fallback */
    char p[1024];
    lower_copy(p, sizeof p, process_path);
    for (char *c = p; *c; c++) if (*c == '/') *c = '\\';
    char *last = strrchr(p, '\\');
    if (last) *last = 0; /* directory only: file name itself must not count */
    return has(p, "discord");
}

EgVerdict eg_session_verdict(const EgSession *s) {
    if (s->is_system_sounds) return EG_VERDICT_SYSTEM;
    if (s->flow == EG_FLOW_CAPTURE) return EG_VERDICT_MIC_INPUT;
    if (s->vkind == EG_VK_SONAR) {
        switch (s->channel) {
        case EG_CH_MICROPHONE: return s->is_discord ? EG_VERDICT_ECHO_PATH : EG_VERDICT_APP;
        case EG_CH_STREAM:     return s->is_discord ? EG_VERDICT_POSSIBLE_ECHO : EG_VERDICT_APP;
        case EG_CH_CHAT:       return s->is_discord ? EG_VERDICT_VOICE_ROOM : EG_VERDICT_APP;
        case EG_CH_MEDIA:      return EG_VERDICT_MEDIA;
        case EG_CH_GAME:       return EG_VERDICT_GAME;
        case EG_CH_AUX:        return EG_VERDICT_AUX;
        default: break;
        }
    }
    return s->is_discord ? EG_VERDICT_DISCORD_OTHER : EG_VERDICT_APP;
}

int eg_is_safe_mute_target(const EgSession *s) {
    return s->is_discord
        && s->flow == EG_FLOW_RENDER
        && s->vkind == EG_VK_SONAR
        && s->channel == EG_CH_MICROPHONE
        && s->pid != 0
        && s->endpoint_id[0] != 0
        && s->session_id[0] != 0;
}

int eg_plan_action(const EgSession *s, EgMode mode, int protection_on) {
    if (!protection_on) return 0;
    if (mode == EG_MODE_DIAGNOSE) return 0;
    if (s->is_muted) return 0;
    if (eg_is_safe_mute_target(s))
        return mode == EG_MODE_AUTO ? 1 : 2;
    /* Stream channel: assisted-only, never automatic. */
    if (mode == EG_MODE_ASSISTED && s->is_discord && s->flow == EG_FLOW_RENDER
        && s->vkind == EG_VK_SONAR && s->channel == EG_CH_STREAM
        && s->pid != 0 && s->endpoint_id[0] && s->session_id[0])
        return 2;
    return 0;
}

int eg_selfwatch_channel_count(const EgSession *sessions, int count) {
    int seen_chat = 0, seen_media = 0, seen_game = 0, seen_stream = 0;
    for (int i = 0; i < count; i++) {
        const EgSession *s = &sessions[i];
        if (!s->is_discord || s->flow != EG_FLOW_RENDER || s->vkind != EG_VK_SONAR) continue;
        if (s->state != 1) continue; /* active only */
        switch (s->channel) {
        case EG_CH_CHAT: seen_chat = 1; break;
        case EG_CH_MEDIA: seen_media = 1; break;
        case EG_CH_GAME: seen_game = 1; break;
        case EG_CH_STREAM: seen_stream = 1; break;
        default: break;
        }
    }
    return seen_chat + seen_media + seen_game + seen_stream;
}

int eg_journal_format(const EgJournalEntry *e, char *buf, int buf_size) {
    int n = snprintf(buf, (size_t)buf_size, "v1\t%lu\t%d\t%s\t%s\n",
                     e->pid, e->original_muted ? 1 : 0, e->endpoint_id, e->session_id);
    if (n < 0 || n >= buf_size) return -1;
    return n;
}

int eg_journal_parse(const char *line, EgJournalEntry *out) {
    if (!line || !out) return 0;
    char copy[1400];
    lower_copy(copy, sizeof copy, ""); /* silence: real copy below */
    size_t len = strlen(line);
    if (len == 0 || len >= sizeof copy) return 0;
    memcpy(copy, line, len + 1);
    while (len && (copy[len-1] == '\n' || copy[len-1] == '\r')) copy[--len] = 0;
    if (!len) return 0;
    char *fields[5];
    int nf = 0;
    char *p = copy;
    fields[nf++] = p;
    for (; *p && nf < 5; p++) {
        if (*p == '\t') { *p = 0; fields[nf++] = p + 1; }
    }
    if (nf != 5) return 0;
    if (strcmp(fields[0], "v1") != 0) return 0;
    char *end = NULL;
    unsigned long pid = strtoul(fields[1], &end, 10);
    if (!end || *end || pid == 0) return 0;
    if (strcmp(fields[2], "0") != 0 && strcmp(fields[2], "1") != 0) return 0;
    if (!fields[3][0] || !fields[4][0]) return 0;
    if (strlen(fields[3]) >= sizeof out->endpoint_id) return 0;
    if (strlen(fields[4]) >= sizeof out->session_id) return 0;
    memset(out, 0, sizeof *out);
    out->pid = pid;
    out->original_muted = fields[2][0] == '1';
    strcpy(out->endpoint_id, fields[3]);
    strcpy(out->session_id, fields[4]);
    return 1;
}

int eg_triple_match(const char *ep_a, const char *sid_a, unsigned long pid_a,
                    const char *ep_b, const char *sid_b, unsigned long pid_b) {
    return pid_a != 0 && pid_a == pid_b
        && ep_a && ep_b && strcmp(ep_a, ep_b) == 0
        && sid_a && sid_b && strcmp(sid_a, sid_b) == 0;
}

const char *eg_channel_name_en(EgChannel ch) {
    switch (ch) {
    case EG_CH_GAME: return "Game";
    case EG_CH_CHAT: return "Chat";
    case EG_CH_MEDIA: return "Media";
    case EG_CH_AUX: return "Aux";
    case EG_CH_MICROPHONE: return "Microphone";
    case EG_CH_STREAM: return "Stream";
    default: return "-";
    }
}
