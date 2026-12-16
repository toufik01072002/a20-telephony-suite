#include "telephony.h"
#include <alsa/asoundlib.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * Configuration audio officielle extraite des binaires Samsung SM-A205W :
 *   - /system/vendor/lib/hw/audio.primary.exynos7884B.so (pcm_config_vc_abox / pcm_config_vc_nb)
 *   - /system/vendor/etc/mixer_paths.xml (baseband_link="4", baseband_capture_link="10", incall_nb-*)
 *   - /system/vendor/etc/mixer_gains.xml (gain-incall_nb-handset, gain-incall_nb-speaker)
 */

static snd_pcm_t *pcm_rx_baseband = NULL; /* hw:0,4 PLAYBACK (baseband_link="4") */
static snd_pcm_t *pcm_tx_baseband = NULL; /* hw:0,10 CAPTURE (baseband_capture_link="10") */
static pthread_t pcm_keepalive_tid;
static volatile bool voice_active = false;
static bool desktop_audio_paused = false;

static void pause_desktop_audio(void) {
    if (!desktop_audio_paused) {
        system("killall -STOP pipewire wireplumber pulseaudio 2>/dev/null");
        desktop_audio_paused = true;
    }
}

static void resume_desktop_audio(void) {
    if (desktop_audio_paused) {
        system("killall -CONT pipewire wireplumber pulseaudio 2>/dev/null");
        desktop_audio_paused = false;
    }
}

static void tinymix_set(const char *ctrl, const char *val) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "amixer -c 0 cset name='%s' '%s' >/dev/null 2>&1", ctrl, val);
    system(cmd);
}

static void apply_samsung_voice_mixer(int speaker) {
    tinymix_set("ABOX Sampling Rate Mixer", "48000");
    tinymix_set("ABOX Sampling Rate Out1", "48000");
    tinymix_set("ABOX Sampling Rate Out2", "48000");
    tinymix_set("ABOX Sampling Rate Recp", "48000");
    tinymix_set("ABOX Sampling Rate Inmux0", "48000");
    tinymix_set("ABOX Sampling Rate Inmux1", "48000");

    tinymix_set("ABOX SPUS ASRC0", "On");
    tinymix_set("ABOX SPUS ASRC1", "On");
    tinymix_set("ABOX SPUS ASRC2", "On");
    tinymix_set("ABOX SPUS ASRC3", "On");
    tinymix_set("ABOX SPUM ASRC0", "On");
    tinymix_set("ABOX SPUM ASRC1", "On");
    tinymix_set("ABOX SPUM ASRC2", "On");

    tinymix_set("ADCL Mixer MIC1L Switch", "0");
    tinymix_set("ADCR Mixer MIC1R Switch", "0");
    tinymix_set("ADCL Mixer MIC2L Switch", "0");
    tinymix_set("ADCR Mixer MIC2R Switch", "0");
    tinymix_set("ADCL Mixer MIC3L Switch", "0");
    tinymix_set("ADCR Mixer MIC3R Switch", "0");

    if (speaker) {
        /* incall_nb-speaker + gain-incall_nb-speaker + incall_nb-speaker-mic (dev-dual-invert-mic) */
        tinymix_set("EP EP On", "0");
        tinymix_set("HP HP On", "0");

        tinymix_set("ABOX ERAP info Bypass On", "1");
        tinymix_set("ABOX ERAP info DSM On", "0");
        tinymix_set("ABOX NSRC3", "UAIF3");
        tinymix_set("ABOX SPUS OUT7", "SIFS1");
        tinymix_set("ABOX SIFS1", "SPUS OUT7");
        tinymix_set("ABOX UAIF SPK3", "SIFS1");

        tinymix_set("DAC Gain", "55");
        tinymix_set("Speaker Volume", "119");
        tinymix_set("ABOX Sound Type", "SPEAKER");

        tinymix_set("ABOX NSRC1", "UAIF0");
        tinymix_set("ADCL Mixer MIC2L Switch", "1");
        tinymix_set("ADCR Mixer MIC1R Switch", "1");
        tinymix_set("MIC1 MIC1 On", "1");
        tinymix_set("MIC2 MIC2 On", "1");
        tinymix_set("MIC1 Boost Volume", "1");
        tinymix_set("MIC2 Boost Volume", "2");
    } else {
        /* incall_nb-handset + gain-incall_nb-handset + incall_nb-handset-mic (dev-dual-mic) */
        tinymix_set("HP HP On", "0");
        tinymix_set("ABOX ERAP info Bypass On", "0");
        tinymix_set("ABOX UAIF SPK3", "RESERVED");
        tinymix_set("ABOX SPUS OUT0", "SIFS0");
        tinymix_set("ABOX UAIF SPK0", "SIFS0");
        tinymix_set("EP EP On", "1");

        tinymix_set("DAC Gain", "150");
        tinymix_set("Earphone Volume", "0");
        tinymix_set("ABOX Sound Type", "VOICE");

        tinymix_set("ABOX NSRC1", "UAIF0");
        tinymix_set("ADCL Mixer MIC1L Switch", "1");
        tinymix_set("ADCR Mixer MIC2R Switch", "1");
        tinymix_set("MIC1 MIC1 On", "1");
        tinymix_set("MIC2 MIC2 On", "1");
        tinymix_set("MIC3 MIC3 On", "0");
        tinymix_set("MIC1 Boost Volume", "2");
        tinymix_set("MIC2 Boost Volume", "2");
    }
}

static snd_pcm_t *open_samsung_vc_pcm(const char *dev, snd_pcm_stream_t stream) {
    snd_pcm_t *handle = NULL;
    snd_pcm_hw_params_t *hw = NULL;
    int err;

    if ((err = snd_pcm_open(&handle, dev, stream, SND_PCM_NONBLOCK)) < 0) {
        fprintf(stderr, "[audio_hal] snd_pcm_open(%s) err: %s\n", dev, snd_strerror(err));
        return NULL;
    }

    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(handle, hw);
    snd_pcm_hw_params_set_access(handle, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_hw_params_set_format(handle, hw, SND_PCM_FORMAT_S16_LE);

    unsigned int channels = 2;
    snd_pcm_hw_params_set_channels_near(handle, hw, &channels);

    unsigned int rate = 48000;
    snd_pcm_hw_params_set_rate_near(handle, hw, &rate, 0);

    snd_pcm_uframes_t period_size = 160;
    unsigned int periods = 2;
    snd_pcm_hw_params_set_period_size_near(handle, hw, &period_size, 0);
    snd_pcm_hw_params_set_periods_near(handle, hw, &periods, 0);

    if ((err = snd_pcm_hw_params(handle, hw)) < 0) {
        fprintf(stderr, "[audio_hal] hw_params(%s) 160x2 err: %s -> tentative 480x4\n", dev, snd_strerror(err));
        snd_pcm_hw_params_any(handle, hw);
        snd_pcm_hw_params_set_access(handle, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
        snd_pcm_hw_params_set_format(handle, hw, SND_PCM_FORMAT_S16_LE);
        channels = 2;
        rate = 48000;
        period_size = 480;
        periods = 4;
        snd_pcm_hw_params_set_channels_near(handle, hw, &channels);
        snd_pcm_hw_params_set_rate_near(handle, hw, &rate, 0);
        snd_pcm_hw_params_set_period_size_near(handle, hw, &period_size, 0);
        snd_pcm_hw_params_set_periods_near(handle, hw, &periods, 0);

        if ((err = snd_pcm_hw_params(handle, hw)) < 0) {
            fprintf(stderr, "[audio_hal] hw_params(%s) echec final: %s\n", dev, snd_strerror(err));
            snd_pcm_close(handle);
            return NULL;
        }
    }

    snd_pcm_prepare(handle);
    snd_pcm_start(handle);
    fprintf(stderr, "[audio_hal] DAI %s ouvert OK (%u Hz, %u ch, period=%lu, periods=%u, S16_LE)\n",
            dev, rate, channels, (unsigned long)period_size, periods);
    return handle;
}

static void *pcm_keepalive_thread(void *arg) {
    (void)arg;
    int16_t silence[320 * 2] = {0};
    int16_t capture_buf[320 * 2];

    while (voice_active) {
        if (pcm_rx_baseband) {
            snd_pcm_sframes_t w = snd_pcm_writei(pcm_rx_baseband, silence, 160);
            if (w == -EPIPE) snd_pcm_prepare(pcm_rx_baseband);
        }
        if (pcm_tx_baseband) {
            snd_pcm_sframes_t r = snd_pcm_readi(pcm_tx_baseband, capture_buf, 160);
            if (r == -EPIPE) snd_pcm_prepare(pcm_tx_baseband);
        }
        usleep(3000);
    }
    return NULL;
}

static void close_voice_pcms(void) {
    if (voice_active) {
        voice_active = false;
        pthread_join(pcm_keepalive_tid, NULL);
    }
    if (pcm_rx_baseband) {
        snd_pcm_drop(pcm_rx_baseband);
        snd_pcm_close(pcm_rx_baseband);
        pcm_rx_baseband = NULL;
    }
    if (pcm_tx_baseband) {
        snd_pcm_drop(pcm_tx_baseband);
        snd_pcm_close(pcm_tx_baseband);
        pcm_tx_baseband = NULL;
    }
}

void audio_hal_apply_path(const char *path_name) {
    if (!path_name) return;
    if (strstr(path_name, "speaker"))
        apply_samsung_voice_mixer(1);
    else if (strstr(path_name, "handset"))
        apply_samsung_voice_mixer(0);
}

int audio_hal_init(const char *xml_path) {
    (void)xml_path;
    audio_hal_set_voice_call(0, 0);
    return 0;
}

void audio_hal_set_mute(int mute) {
    if (mute) {
        tinymix_set("MIC1 MIC1 On", "0");
        tinymix_set("MIC2 MIC2 On", "0");
    } else if (voice_active) {
        tinymix_set("MIC1 MIC1 On", "1");
        tinymix_set("MIC2 MIC2 On", "1");
    }
}

void audio_hal_set_voice_call(int active, int speaker) {
    if (active) {
        pause_desktop_audio();
        fprintf(stderr, "[audio_hal] Activation voix Samsung Calliope (%s)\n",
                speaker ? "SPEAKER" : "HANDSET");
        apply_samsung_voice_mixer(speaker);

        if (!voice_active) {
            pcm_rx_baseband = open_samsung_vc_pcm("hw:0,4", SND_PCM_STREAM_PLAYBACK);
            pcm_tx_baseband = open_samsung_vc_pcm("hw:0,10", SND_PCM_STREAM_CAPTURE);
            if (pcm_rx_baseband || pcm_tx_baseband) {
                voice_active = true;
                pthread_create(&pcm_keepalive_tid, NULL, pcm_keepalive_thread, NULL);
            }
        }
    } else {
        fprintf(stderr, "[audio_hal] Restauration audio MEDIA Samsung\n");
        close_voice_pcms();

        tinymix_set("EP EP On", "0");
        tinymix_set("HP HP On", "0");
        tinymix_set("MIC1 MIC1 On", "0");
        tinymix_set("MIC2 MIC2 On", "0");
        tinymix_set("MIC3 MIC3 On", "0");
        tinymix_set("ADCL Mixer MIC1L Switch", "0");
        tinymix_set("ADCR Mixer MIC1R Switch", "0");
        tinymix_set("ADCL Mixer MIC2L Switch", "0");
        tinymix_set("ADCR Mixer MIC2R Switch", "0");

        tinymix_set("ABOX ERAP info Bypass On", "1");
        tinymix_set("ABOX ERAP info DSM On", "0");
        tinymix_set("ABOX NSRC3", "UAIF3");
        tinymix_set("ABOX SPUS OUT7", "SIFS1");
        tinymix_set("ABOX SIFS1", "SPUS OUT7");
        tinymix_set("ABOX UAIF SPK3", "SIFS1");
        tinymix_set("ABOX Sound Type", "DEFAULT");

        resume_desktop_audio();
    }
}
