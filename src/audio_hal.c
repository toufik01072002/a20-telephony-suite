#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include <alsa/asoundlib.h>
#include <alsa/pcm.h>
#include "telephony.h"

static char *g_xml_paths = NULL;
static char *g_xml_gains = NULL;
static pthread_t g_pcm_thread;
static volatile int g_voice_pcm_running = 0;

static char *load_file_buf(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[sz] = '\0';
    fclose(f);
    return buf;
}

static void alsa_set_ctl(const char *name, const char *val_str) {
    snd_ctl_t *ctl = NULL;
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *val;

    if (snd_ctl_open(&ctl, "hw:0", 0) < 0) return;

    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&val);

    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, name);
    snd_ctl_elem_info_set_id(info, id);

    if (snd_ctl_elem_info(ctl, info) < 0) {
        snd_ctl_close(ctl);
        return;
    }

    snd_ctl_elem_value_set_id(val, id);
    snd_ctl_elem_type_t type = snd_ctl_elem_info_get_type(info);
    unsigned int count = snd_ctl_elem_info_get_count(info);

    if (type == SND_CTL_ELEM_TYPE_BOOLEAN || type == SND_CTL_ELEM_TYPE_INTEGER) {
        long v = strtol(val_str, NULL, 10);
        for (unsigned int i = 0; i < count; i++)
            snd_ctl_elem_value_set_integer(val, i, v);
    } else if (type == SND_CTL_ELEM_TYPE_ENUMERATED) {
        unsigned int items = snd_ctl_elem_info_get_items(info);
        for (unsigned int item = 0; item < items; item++) {
            snd_ctl_elem_info_set_item(info, item);
            if (snd_ctl_elem_info(ctl, info) == 0) {
                if (strcmp(snd_ctl_elem_info_get_item_name(info), val_str) == 0) {
                    for (unsigned int i = 0; i < count; i++)
                        snd_ctl_elem_value_set_enumerated(val, i, item);
                    break;
                }
            }
        }
    }

    snd_ctl_elem_write(ctl, val);
    snd_ctl_close(ctl);
}

static int extract_attr(const char *tag, const char *attr, char *out, size_t out_sz) {
    char key[64];
    snprintf(key, sizeof(key), "%s=\"", attr);
    const char *p = strstr(tag, key);
    if (!p) return -1;
    p += strlen(key);
    const char *end = strchr(p, '"');
    if (!end) return -1;
    size_t len = (size_t)(end - p);
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

static void apply_root_defaults(const char *xml_buf) {
    if (!xml_buf) return;
    const char *first_path = strstr(xml_buf, "<path ");
    if (!first_path) return;
    const char *cur = xml_buf;
    while (cur < first_path) {
        const char *lt = strchr(cur, '<');
        if (!lt || lt >= first_path) break;
        const char *gt = strchr(lt, '>');
        if (!gt || gt >= first_path) break;
        size_t tag_len = (size_t)(gt - lt + 1);
        if (tag_len < 512) {
            char tag[512];
            memcpy(tag, lt, tag_len);
            tag[tag_len] = '\0';
            if (strncmp(tag, "<ctl ", 5) == 0) {
                char ctl_name[128], ctl_val[128];
                if (extract_attr(tag, "name", ctl_name, sizeof(ctl_name)) == 0 &&
                    extract_attr(tag, "value", ctl_val, sizeof(ctl_val)) == 0) {
                    alsa_set_ctl(ctl_name, ctl_val);
                }
            }
        }
        cur = gt + 1;
    }
}

static void apply_path_in_buf(const char *xml_buf, const char *path_name, int depth) {
    if (!xml_buf || depth > 8) return;

    char needle[128];
    snprintf(needle, sizeof(needle), "<path name=\"%s\">", path_name);
    const char *start = strstr(xml_buf, needle);
    if (!start) return;

    start += strlen(needle);
    const char *end = strstr(start, "</path>");
    if (!end) return;

    const char *cur = start;
    while (cur < end) {
        const char *lt = strchr(cur, '<');
        if (!lt || lt >= end) break;
        const char *gt = strchr(lt, '>');
        if (!gt || gt >= end) break;

        size_t tag_len = (size_t)(gt - lt + 1);
        if (tag_len < 512) {
            char tag[512];
            memcpy(tag, lt, tag_len);
            tag[tag_len] = '\0';

            if (strncmp(tag, "<path ", 6) == 0) {
                char sub_name[128];
                if (extract_attr(tag, "name", sub_name, sizeof(sub_name)) == 0) {
                    apply_path_in_buf(g_xml_paths, sub_name, depth + 1);
                    apply_path_in_buf(g_xml_gains, sub_name, depth + 1);
                }
            } else if (strncmp(tag, "<ctl ", 5) == 0) {
                char ctl_name[128], ctl_val[128];
                if (extract_attr(tag, "name", ctl_name, sizeof(ctl_name)) == 0 &&
                    extract_attr(tag, "value", ctl_val, sizeof(ctl_val)) == 0) {
                    alsa_set_ctl(ctl_name, ctl_val);
                }
            }
        }
        cur = gt + 1;
    }
}

void audio_hal_apply_path(const char *path_name) {
    fprintf(stderr, "[audio_hal] Application chemin Android: %s\n", path_name);
    apply_path_in_buf(g_xml_paths, path_name, 0);
    apply_path_in_buf(g_xml_gains, path_name, 0);
}

int audio_hal_init(const char *xml_path) {
    g_xml_paths = load_file_buf(xml_path);
    if (!g_xml_paths) {
        perror("[audio_hal] Impossible d'ouvrir mixer_paths.xml");
        return -1;
    }
    g_xml_gains = load_file_buf("/etc/telephony/mixer_gains.xml");
    fprintf(stderr, "[audio_hal] %s charge (gains: %s)\n",
            xml_path, g_xml_gains ? "OK" : "absent");

    apply_root_defaults(g_xml_paths);
    return 0;
}

static snd_pcm_t *open_voice_pcm(const char *dev, snd_pcm_stream_t dir) {
    snd_pcm_t *pcm = NULL;
    int err = snd_pcm_open(&pcm, dev, dir, SND_PCM_NONBLOCK);
    if (err < 0) {
        fprintf(stderr, "[audio_hal] snd_pcm_open(%s) echoue: %s\n", dev, snd_strerror(err));
        return NULL;
    }
    /* Le lien baseband Calliope fonctionne nativement en 16kHz ou 48kHz stereo S16_LE */
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE,
                           SND_PCM_ACCESS_RW_INTERLEAVED, 2, 16000, 1, 80000) < 0) {
        if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE,
                               SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 80000) < 0) {
            fprintf(stderr, "[audio_hal] snd_pcm_set_params(%s) echoue\n", dev);
            snd_pcm_close(pcm);
            return NULL;
        }
    }
    snd_pcm_prepare(pcm);
    return pcm;
}

/* Maintient les DAI baseband Calliope (hw:0,4 RX + hw:0,10 TX) actifs et les libere proprement */
static void *voice_pcm_keepalive(void *arg) {
    (void)arg;
    snd_pcm_t *pcm_rx = open_voice_pcm("hw:0,4", SND_PCM_STREAM_PLAYBACK);
    snd_pcm_t *pcm_tx = open_voice_pcm("hw:0,10", SND_PCM_STREAM_CAPTURE);
    short buf[640 * 2];
    memset(buf, 0, sizeof(buf));

    if (pcm_rx) {
        /* Amorcer le stream playback pour que samsung-abox active l'horloge I2S/UAIF RX */
        snd_pcm_writei(pcm_rx, buf, 320);
        snd_pcm_start(pcm_rx);
    }
    if (pcm_tx) {
        snd_pcm_start(pcm_tx);
    }

    while (g_voice_pcm_running) {
        if (pcm_tx) {
            snd_pcm_sframes_t r = snd_pcm_readi(pcm_tx, buf, 640);
            if (r < 0 && r != -EAGAIN) {
                snd_pcm_recover(pcm_tx, (int)r, 1);
                snd_pcm_start(pcm_tx);
            }
        }
        usleep(15000);
    }

    /* Liberation propre obligatoire (snd_pcm_drop) pour debloquer le 2e appel sur samsung-abox */
    if (pcm_tx) {
        snd_pcm_drop(pcm_tx);
        snd_pcm_close(pcm_tx);
    }
    if (pcm_rx) {
        snd_pcm_drop(pcm_rx);
        snd_pcm_close(pcm_rx);
    }
    return NULL;
}

void audio_hal_set_voice_call(int active, int speaker) {
    if (g_voice_pcm_running) {
        g_voice_pcm_running = 0;
        pthread_join(g_pcm_thread, NULL);
        usleep(50000);
    }

    if (active) {
        alsa_set_ctl("ABOX Audio Mode", "IN_CALL");
        /* Routage Calliope CP Voice -> UAIF0 (COD3035X) */
        alsa_set_ctl("ABOX SPUS OUT0", "SIFS0");
        alsa_set_ctl("ABOX SIFS0", "SPUS OUT0");
        alsa_set_ctl("ABOX UAIF SPK0", "SIFS0");

        if (speaker) {
            alsa_set_ctl("EP EP On", "0");
            audio_hal_apply_path("incall_nb-speaker");
            audio_hal_apply_path("incall_nb-speaker-mic");
            audio_hal_apply_path("gain-incall-nb-speaker");
            alsa_set_ctl("DAC Gain", "55");
            alsa_set_ctl("Speaker Volume", "117");
        } else {
            audio_hal_apply_path("incall_nb-handset");
            audio_hal_apply_path("incall_nb-handset-mic");
            audio_hal_apply_path("gain-incall-nb-handset");
            alsa_set_ctl("EP EP On", "1");
            alsa_set_ctl("DAC Gain", "144");
            alsa_set_ctl("Earphone Volume", "0");
        }
        alsa_set_ctl("ADC1 Volume", "12");
        alsa_set_ctl("ADC2 Volume", "12");

        g_voice_pcm_running = 1;
        pthread_create(&g_pcm_thread, NULL, voice_pcm_keepalive, NULL);
    } else {
        alsa_set_ctl("EP EP On", "0");
        alsa_set_ctl("ABOX Audio Mode", "NORMAL");
        alsa_set_ctl("ABOX Sound Type", "MEDIA");
        apply_root_defaults(g_xml_paths);
        audio_hal_apply_path("speaker");
        audio_hal_apply_path("gain-media-speaker");
    }
}

void audio_hal_set_mute(int mute) {
    alsa_set_ctl("MIC1 MIC1 On", mute ? "0" : "1");
    alsa_set_ctl("MIC2 MIC2 On", mute ? "0" : "1");
}
