#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <alsa/asoundlib.h>
#include <alsa/pcm.h>
#include "telephony.h"

static pthread_t g_pcm_thread;
static volatile int g_voice_pcm_running = 0;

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

void audio_hal_apply_path(const char *path_name) {
    fprintf(stderr, "[audio_hal] Chemin demande: %s\n", path_name);
}

int audio_hal_init(const char *xml_path) {
    (void)xml_path;
    fprintf(stderr, "[audio_hal] Initialisation matrice Calliope A205W (hw:0)\n");
    return 0;
}

static snd_pcm_t *open_voice_dai(const char *dev, snd_pcm_stream_t dir) {
    snd_pcm_t *pcm = NULL;
    snd_pcm_hw_params_t *hw;
    snd_pcm_format_t fmts[] = {
        SND_PCM_FORMAT_S16_LE,
        SND_PCM_FORMAT_S24_LE,
        SND_PCM_FORMAT_S32_LE,
        SND_PCM_FORMAT_S24_3LE
    };
    unsigned int rate = 48000;
    unsigned int channels = 2;

    int err = snd_pcm_open(&pcm, dev, dir, SND_PCM_NONBLOCK);
    if (err < 0) {
        fprintf(stderr, "[audio_hal] open(%s) ignore: %s\n", dev, snd_strerror(err));
        return NULL;
    }

    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(pcm, hw);
    snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);

    snd_pcm_format_t chosen_fmt = SND_PCM_FORMAT_S16_LE;
    for (size_t i = 0; i < 4; i++) {
        if (snd_pcm_hw_params_test_format(pcm, hw, fmts[i]) == 0) {
            chosen_fmt = fmts[i];
            break;
        }
    }
    snd_pcm_hw_params_set_format(pcm, hw, chosen_fmt);
    snd_pcm_hw_params_set_channels_near(pcm, hw, &channels);
    snd_pcm_hw_params_set_rate_near(pcm, hw, &rate, 0);

    err = snd_pcm_hw_params(pcm, hw);
    if (err < 0) {
        fprintf(stderr, "[audio_hal] hw_params(%s) ignore: %s\n", dev, snd_strerror(err));
        snd_pcm_close(pcm);
        return NULL;
    }

    snd_pcm_prepare(pcm);
    if (dir == SND_PCM_STREAM_CAPTURE) {
        snd_pcm_start(pcm);
    }
    fprintf(stderr, "[audio_hal] DAI %s ouvert (%u Hz, %u ch, fmt=%s)\n",
            dev, rate, channels, snd_pcm_format_name(chosen_fmt));
    return pcm;
}

/* Ouvre les 4 DAI Calliope Android (hw:0,4, hw:0,10, hw:0,2, hw:0,11) */
static void *voice_pcm_keepalive(void *arg) {
    (void)arg;
    snd_pcm_t *p_rx1 = open_voice_dai("hw:0,4", SND_PCM_STREAM_PLAYBACK);
    snd_pcm_t *p_tx1 = open_voice_dai("hw:0,10", SND_PCM_STREAM_CAPTURE);
    snd_pcm_t *p_rx2 = open_voice_dai("hw:0,2", SND_PCM_STREAM_PLAYBACK);
    snd_pcm_t *p_tx2 = open_voice_dai("hw:0,11", SND_PCM_STREAM_CAPTURE);
    unsigned char buf[960 * 8];

    while (g_voice_pcm_running) {
        if (p_tx1) {
            snd_pcm_sframes_t r = snd_pcm_readi(p_tx1, buf, 480);
            if (r < 0 && r != -EAGAIN) {
                snd_pcm_recover(p_tx1, (int)r, 1);
                snd_pcm_start(p_tx1);
            }
        }
        if (p_tx2) {
            snd_pcm_sframes_t r = snd_pcm_readi(p_tx2, buf, 480);
            if (r < 0 && r != -EAGAIN) {
                snd_pcm_recover(p_tx2, (int)r, 1);
                snd_pcm_start(p_tx2);
            }
        }
        usleep(15000);
    }

    if (p_tx1) { snd_pcm_drop(p_tx1); snd_pcm_close(p_tx1); }
    if (p_tx2) { snd_pcm_drop(p_tx2); snd_pcm_close(p_tx2); }
    if (p_rx1) { snd_pcm_drop(p_rx1); snd_pcm_close(p_rx1); }
    if (p_rx2) { snd_pcm_drop(p_rx2); snd_pcm_close(p_rx2); }
    return NULL;
}

void audio_hal_set_voice_call(int active, int speaker) {
    if (active) {
        if (g_voice_pcm_running) {
            g_voice_pcm_running = 0;
            pthread_join(g_pcm_thread, NULL);
            usleep(50000);
        }
        fprintf(stderr, "[audio_hal] Activation voix Calliope (%s)\n", speaker ? "SPEAKER" : "HANDSET");
        system("killall -STOP pipewire wireplumber 2>/dev/null || true");

        alsa_set_ctl("ABOX Audio Mode", "IN_CALL");
        alsa_set_ctl("ABOX SPUS ASRC0", "On");
        alsa_set_ctl("ABOX SPUM ASRC2", "On");
        alsa_set_ctl("ABOX ERAP info DSM On", "0");
        alsa_set_ctl("ABOX UAIF SPK0", "SIFS0");
        alsa_set_ctl("ABOX UAIF SPK2", "SIFS2");
        alsa_set_ctl("ABOX UAIF SPK3", "SIFS1");
        alsa_set_ctl("ABOX SPUS OUT7", "SIFS1");
        alsa_set_ctl("ABOX SIFS1", "SPUS OUT7");
        alsa_set_ctl("ABOX NSRC1", "UAIF0");
        alsa_set_ctl("ABOX NSRC3", "UAIF3");

        alsa_set_ctl("ADCL Mixer MIC1L Switch", "1");
        alsa_set_ctl("ADCR Mixer MIC2R Switch", "1");
        alsa_set_ctl("MIC1 Boost Volume", "2");
        alsa_set_ctl("MIC1 MIC1 On", "1");
        alsa_set_ctl("MIC2 MIC2 On", "1");

        alsa_set_ctl("AVC Bypass Mode", "1");
        alsa_set_ctl("DAC Gain", "150");
        alsa_set_ctl("DAC Soft Mute", "0");
        alsa_set_ctl("Force AMP Power Down", "0");

        if (speaker) {
            alsa_set_ctl("ABOX Sound Type", "SPEAKER");
            alsa_set_ctl("ABOX ERAP info Bypass On", "1");
            alsa_set_ctl("EP EP On", "0");
            alsa_set_ctl("Speaker Mute Switch(1:muted_0:un)", "0");
            alsa_set_ctl("Speaker Volume", "119");
        } else {
            alsa_set_ctl("ABOX Sound Type", "VOICE");
            alsa_set_ctl("ABOX ERAP info Bypass On", "0");
            alsa_set_ctl("Speaker Mute Switch(1:muted_0:un)", "1");
            alsa_set_ctl("Earphone Volume", "10");
            alsa_set_ctl("EP EP On", "1");
        }

        g_voice_pcm_running = 1;
        pthread_create(&g_pcm_thread, NULL, voice_pcm_keepalive, NULL);
    } else {
        if (!g_voice_pcm_running) return;
        g_voice_pcm_running = 0;
        pthread_join(g_pcm_thread, NULL);
        usleep(50000);

        fprintf(stderr, "[audio_hal] Restauration audio MEDIA SMA1301\n");
        alsa_set_ctl("ABOX Audio Mode", "NORMAL");
        alsa_set_ctl("MIC1 MIC1 On", "0");
        alsa_set_ctl("MIC2 MIC2 On", "0");
        alsa_set_ctl("ADCL Mixer MIC1L Switch", "0");
        alsa_set_ctl("ADCR Mixer MIC2R Switch", "0");
        alsa_set_ctl("EP EP On", "0");
        alsa_set_ctl("AVC Bypass Mode", "0");
        alsa_set_ctl("DAC Gain", "55");
        alsa_set_ctl("ABOX Sound Type", "DEFAULT");
        alsa_set_ctl("ABOX SPUS ASRC0", "Off");
        alsa_set_ctl("ABOX SPUM ASRC2", "Off");
        alsa_set_ctl("ABOX SPUS OUT0", "SIFS1");
        alsa_set_ctl("ABOX SIFS1", "SPUS OUT0");
        alsa_set_ctl("ABOX UAIF SPK3", "SIFS1");
        alsa_set_ctl("Force AMP Power Down", "0");
        alsa_set_ctl("Speaker Mute Switch(1:muted_0:un)", "0");
        alsa_set_ctl("DAC Soft Mute", "0");
        alsa_set_ctl("Speaker Volume", "119");
        system("killall -CONT pipewire wireplumber 2>/dev/null || true");
    }
}

void audio_hal_set_mute(int mute) {
    alsa_set_ctl("MIC1 MIC1 On", mute ? "0" : "1");
    alsa_set_ctl("MIC2 MIC2 On", mute ? "0" : "1");
}
