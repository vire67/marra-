/* EchoGuard core logic: platform-neutral, host-testable.
   No Windows headers here. All strings UTF-8. */
#ifndef EG_CORE_H
#define EG_CORE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    EG_CH_NONE = 0, EG_CH_GAME, EG_CH_CHAT, EG_CH_MEDIA,
    EG_CH_AUX, EG_CH_MICROPHONE, EG_CH_STREAM
} EgChannel;

typedef enum {
    EG_VK_NONE = 0, EG_VK_SONAR, EG_VK_VOICEMEETER,
    EG_VK_WAVELINK, EG_VK_CABLE, EG_VK_OTHER_VIRTUAL
} EgVirtualKind;

typedef enum { EG_FLOW_RENDER = 0, EG_FLOW_CAPTURE = 1 } EgFlow;

typedef enum {
    EG_MODE_DIAGNOSE = 0, EG_MODE_ASSISTED = 1, EG_MODE_AUTO = 2
} EgMode;

/* One audio session as seen by the engine. */
typedef struct {
    char endpoint_id[512];
    char session_id[512];
    char endpoint_name[256];
    char process_name[128];
    unsigned long pid;
    EgFlow flow;
    EgChannel channel;
    EgVirtualKind vkind;
    int is_discord;
    int is_system_sounds;
    int state;          /* 0 inactive, 1 active, 2 expired */
    int is_muted;
    float volume;       /* 0..1 */
} EgSession;

typedef enum {
    EG_VERDICT_ECHO_PATH = 0,   /* Discord on Sonar Microphone render: mute target */
    EG_VERDICT_POSSIBLE_ECHO,   /* Discord on Sonar Stream render: assisted only   */
    EG_VERDICT_VOICE_ROOM,      /* Discord on Sonar Chat: voice room, untouched    */
    EG_VERDICT_MEDIA,           /* Discord/app on Sonar Media: media, untouched    */
    EG_VERDICT_GAME,            /* Sonar Game: app/game audio for share, untouched */
    EG_VERDICT_AUX,             /* Sonar Aux: untouched                            */
    EG_VERDICT_MIC_INPUT,       /* capture endpoint session: untouched             */
    EG_VERDICT_DISCORD_OTHER,   /* Discord elsewhere: untouched                    */
    EG_VERDICT_APP,             /* other app audio: untouched                      */
    EG_VERDICT_SYSTEM           /* system sounds: untouched                        */
} EgVerdict;

/* Classify an endpoint friendly name into Sonar channel + virtual kind. */
void eg_classify_endpoint(const char *friendly_name, EgChannel *ch, EgVirtualKind *vk);

/* Discord identity: exe name must match a known client; if a path is given,
   its directory must also mention discord (renamed-impostor guard). */
int eg_is_discord_process(const char *process_name, const char *process_path);

EgVerdict eg_session_verdict(const EgSession *s);

/* Safety gate: the ONLY sessions EchoGuard may ever mute.
   Discord + render + Sonar Microphone channel + valid identity triple. */
int eg_is_safe_mute_target(const EgSession *s);

/* Planner decision for one session under a mode.
   Returns: 0 = do nothing, 1 = mute now (auto), 2 = ask user first. */
int eg_plan_action(const EgSession *s, EgMode mode, int protection_on);

/* Self-watch loop heuristic: Discord active on >=2 distinct Sonar render
   channels among {Chat, Media, Game, Stream} suggests the user may be
   watching their own stream on this PC (stream audio re-enters the share).
   Returns number of distinct such channels; >=2 means warn (likely, not sure). */
int eg_selfwatch_channel_count(const EgSession *sessions, int count);

/* Journal: one owned change per line, tab separated:
   v1 \t pid \t original_muted \t endpoint_id \t session_id \n
   IDs never contain tabs/newlines (MMDevice/session identifiers). */
typedef struct {
    unsigned long pid;
    int original_muted;
    char endpoint_id[512];
    char session_id[512];
} EgJournalEntry;

/* Format one entry into buf. Returns length or -1. */
int eg_journal_format(const EgJournalEntry *e, char *buf, int buf_size);
/* Parse one line. Returns 1 on success, 0 on malformed/blank. */
int eg_journal_parse(const char *line, EgJournalEntry *out);
/* Exact triple match used before restoring/muting. */
int eg_triple_match(const char *ep_a, const char *sid_a, unsigned long pid_a,
                    const char *ep_b, const char *sid_b, unsigned long pid_b);

const char *eg_channel_name_en(EgChannel ch);

#ifdef __cplusplus
}
#endif
#endif
