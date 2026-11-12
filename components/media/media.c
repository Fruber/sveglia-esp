#include "media.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "sdcard.h"

static const char *TAG = "media";

esp_err_t media_init(void)
{
    if (!sdcard_is_mounted()) return ESP_ERR_INVALID_STATE;
    if (mkdir(MEDIA_DIR, 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "impossibile creare %s (errno %d)", MEDIA_DIR, errno);
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool media_name_valid(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    if (len < 5 || len >= MEDIA_NAME_MAX || name[0] == '.') return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c > 0x7e || strchr("/\\:*?\"<>|", c)) return false;
    }
    return strcasecmp(name + len - 4, ".mp3") == 0;
}

static int cmp_files(const void *a, const void *b)
{
    return strcasecmp(((const media_file_t *)a)->name, ((const media_file_t *)b)->name);
}

int media_list(media_file_t *out, int max)
{
    if (!sdcard_is_mounted()) return 0;
    DIR *d = opendir(MEDIA_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d)) != NULL) {
        if (e->d_type == DT_DIR || !media_name_valid(e->d_name)) continue;
        char path[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 2];
        media_path(e->d_name, path, sizeof(path));
        struct stat st;
        if (stat(path, &st) != 0) continue;
        strlcpy(out[n].name, e->d_name, sizeof(out[n].name));
        out[n].size = (uint32_t)st.st_size;
        n++;
    }
    closedir(d);
    qsort(out, n, sizeof(out[0]), cmp_files);
    return n;
}

void media_path(const char *name, char *buf, size_t len)
{
    snprintf(buf, len, "%s/%.*s", MEDIA_DIR, MEDIA_NAME_MAX - 1, name);   /* lunghezza massima nota al compilatore */
}

void media_tmp_path(const char *name, char *buf, size_t len)
{
    snprintf(buf, len, "%s/%.*s.tmp", MEDIA_DIR, MEDIA_NAME_MAX - 1, name);
}

esp_err_t media_upload_commit(const char *name)
{
    if (!media_name_valid(name)) return ESP_ERR_INVALID_ARG;
    char tmp[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 8], dst[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 2];
    media_tmp_path(name, tmp, sizeof(tmp));
    media_path(name, dst, sizeof(dst));
    unlink(dst);   /* FAT non sovrascrive con rename */
    return rename(tmp, dst) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t media_delete(const char *name)
{
    if (!media_name_valid(name)) return ESP_ERR_INVALID_ARG;
    char path[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 2];
    media_path(name, path, sizeof(path));
    return unlink(path) == 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}
