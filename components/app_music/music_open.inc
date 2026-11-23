/* External file handoff. The existing catalog worker, playlist and player own
 * every read and playback transition; this adapter owns only the pending path
 * and the optional return from its pushed player. */
static char s_external_file[NAME_LEN];
static lv_timer_t *s_external_timer;
static unsigned s_external_epoch;
static void (*s_external_return)(bool opened);

static bool external_back(void)
{
    if (!s_external_return) {
        return false;
    }
    void (*back)(bool) = s_external_return;
    s_external_return = NULL;
    back(true);
    return true;
}
static void external_player_destroy(void)
{
    s_external_return = NULL;
    now_playing_destroy();
}
static void external_tick(lv_timer_t *timer)
{
    if (strcmp(os_app_current(), "music") != 0 || s_scan_epoch != s_external_epoch) {
        s_external_return = NULL;
        s_external_timer = NULL;
        lv_timer_delete(timer);
        return;
    }
    if (s_loading) {
        return;
    }
    s_external_timer = NULL;
    lv_timer_delete(timer);
    int index = -1;
    for (int i = 0; i < s_count; i++) {
        if (!strcmp(s_tracks[i].file, s_external_file)) {
            index = i;
            break;
        }
    }
    unsigned generation = s_pl_generation;
    if (index >= 0) {
        player_adopt_folder();
    }
    if (index < 0 || generation == s_pl_generation) {
        void (*back)(bool) = s_external_return;
        s_external_return = NULL;
        if (back) {
            back(false);
        } else {
            set_text_if(s_path_label, T(M_READERROR));
        }
        return;
    }
    player_start(index);
    const os_view_t view = {
        .on_create = now_playing, .on_destroy = external_player_destroy, .on_back = external_back};
    os_view_push(&view);
}
bool app_music_play_file(const char *path, void (*on_return)(bool opened))
{
    if (!path || !s_scan_task || strncmp(path, ROOT_DIR "/", sizeof(ROOT_DIR)) != 0 ||
        strlen(path) >= OS_DIR_PATH_MAX ||
        (!os_dirwalk_ext_is(path, ".mp3") && !os_dirwalk_ext_is(path, ".wav")) || !board_sd_mounted()) {
        return false;
    }
    char directory[OS_DIR_PATH_MAX];
    strlcpy(directory, path, sizeof directory);
    char *slash = strrchr(directory, '/');
    if (!slash || !slash[1] || strlen(slash + 1) >= sizeof s_external_file) {
        return false;
    }
    strlcpy(s_external_file, slash + 1, sizeof s_external_file);
    *slash = 0;
    if (s_external_timer) {
        lv_timer_delete(s_external_timer);
        s_external_timer = NULL;
    }
    s_external_return = NULL;
    os_app_open("music");
    if (strcmp(os_app_current(), "music") != 0 || !s_scan_task) {
        return false;
    }
    s_external_return = on_return;
    strlcpy(s_dir, directory, sizeof s_dir);
    s_history_n = 0;
    s_fresh_open = false;
    s_loading = true;
    s_restore_scroll = 0;
    scan_dir();
    s_external_epoch = s_scan_epoch;
    refresh_view();
    s_external_timer = lv_timer_create(external_tick, 40, NULL);
    return true;
}
