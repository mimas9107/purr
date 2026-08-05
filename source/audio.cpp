/* The Clear BSD License
 *
 * Copyright (c) 2025 EdgeImpulse Inc.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted (subject to the limitations in the disclaimer
 * below) provided that the following conditions are met:
 *
 *   * Redistributions of source code must retain the above copyright notice,
 *   this list of conditions and the following disclaimer.
 *
 *   * Redistributions in binary form must reproduce the above copyright
 *   notice, this list of conditions and the following disclaimer in the
 *   documentation and/or other materials provided with the distribution.
 *
 *   * Neither the name of the copyright holder nor the names of its
 *   contributors may be used to endorse or promote products derived from this
 *   software without specific prior written permission.
 *
 * NO EXPRESS OR IMPLIED LICENSES TO ANY PARTY'S PATENT RIGHTS ARE GRANTED BY
 * THIS LICENSE. THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
 * CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 * PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER
 * IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <string.h>
#include <string>
#include <math.h>
#include <time.h>
#include <thread>
#include <vector>
#include <errno.h>
#include "edge-impulse-sdk/classifier/ei_run_classifier.h"
#include <alsa/asoundlib.h>
#include "inc/freeform_output_helper.h"
#include "edge-impulse-sdk/dsp/kissfft/kiss_fftr.h"
#include "edge-impulse-sdk/dsp/kissfft/kiss_fft.h"

// Define M_PI if not available
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// WebSocket client module (IXWebSocket C++ library)
#include "ws_client.h"

// Forward declarations
int microphone_audio_signal_get_data(size_t, size_t, float *);
static int init_fft_vad();
static void deinit_fft_vad();
static float calculate_fft_voice_energy(const int16_t *buffer, size_t length);

// WebSocket server settings
static std::string ws_server_url = "ws://192.168.1.16:8000/ws/laptop_01";
static std::string ws_device_id = "laptop_01";

static bool use_debug = false; // Set this to true to see e.g. features generated from the raw signal and log WAV files

static int16_t classifier_buffer[EI_CLASSIFIER_RAW_SAMPLE_COUNT * sizeof(int16_t)]; // full classifier buffer (used for debug)
static int16_t classifier_slice_buffer[EI_CLASSIFIER_SLICE_SIZE * sizeof(int16_t)]; // slice classifier buffer (used to classify)

// Wake word + VAD settings
static const char *wake_label = "heymiaomiao";
static float wake_threshold = EI_CLASSIFIER_THRESHOLD;
static float vad_rms_threshold = 0.01f; // normalized RMS (0.0 - 1.0)
static uint32_t wake_cooldown_ms = 1000;
static float last_vad_rms = 0.0f;
static bool last_vad = false;
static uint64_t slice_counter = 0;
static uint64_t last_wake_slice = (uint64_t)-1;

// FFT-based VAD settings (matching ESP32 config)
static const int FFT_SIZE = 512;
static const int FFT_FREQ_MIN = 300;      // Human speech lower bound (Hz)
static const int FFT_FREQ_MAX = 3400;     // Human speech upper bound (Hz)
static const float FFT_ENERGY_THRESHOLD = 8000.0f;  // Higher threshold to filter background noise
static float fft_energy_threshold = FFT_ENERGY_THRESHOLD;
static float fft_smoothing_factor = 0.01f; // Exponential smoothing for FFT energy
static float last_fft_energy = 0.0f;
static bool use_fft_vad = true;

// FFT state
static kiss_fftr_cfg fft_cfg = nullptr;
static bool fft_initialized = false;

// VAD statistics
static uint32_t vad_fft_triggers = 0;
static uint32_t vad_rms_triggers = 0;
static float vad_fft_avg = 0.0f;
static float vad_rms_avg = 0.0f;

// Adaptive VAD settings
static bool use_adaptive_vad = false;
static float adaptive_noise_floor = 0.0f;
static float adaptive_threshold_multiplier = 3.0f;  // VAD threshold = noise_floor * multiplier
static bool adaptive_vad_calibrated = false;
static uint32_t adaptive_calibration_samples = 0;
static const uint32_t ADAPTIVE_CALIBRATION_COUNT = 100;  // ~3 seconds at 25 slices/sec

// SNR-based VAD settings
static bool use_snr_vad = false;
static float snr_threshold = 3.0f;  // Signal-to-noise ratio threshold (linear)
static float snr_noise_floor = 0.0f;
static float snr_smoothing = 0.1f;

// Audio gain settings
static float audio_gain = 1.0f;  // Default: no gain (1.0 = 100%)
static bool use_audio_gain = false;

#include <atomic>

// Voice client settings (for sending audio to server after wake)
static bool use_voice_client = false;
static int record_after_wake_sec = 3;
static bool voice_client_triggered = false;

// Async mode: track if a transmission is in progress
static std::atomic<bool> g_ws_thread_running{false};

// Latest wake word confidence (read by the streaming sender)
static std::atomic<float> g_wake_confidence{0.0f};

// Streaming VAD: how many consecutive below-threshold slices we tolerate
// before ending the stream early. At 16kHz / EI_CLASSIFIER_SLICE_SIZE slices
// per second, a slice is ~16-32ms. 12 slices ≈ 300-400ms of trailing silence.
static int g_stream_silence_slices = 0;
static const int STREAM_VAD_SILENCE_SLICES = 12;
static const int STREAM_VAD_MIN_SLICES     = 6;   // ~200ms minimum before early-end is allowed

// libalsa state
static snd_pcm_t *capture_handle;
static int channels = 1;
static unsigned int rate = EI_CLASSIFIER_FREQUENCY;
static snd_pcm_format_t format = SND_PCM_FORMAT_S16_LE;
static char *card;

/**
 * Initialize the alsa library
 */
int init_alsa(bool debug = false) {
    int err;

    snd_pcm_hw_params_t *hw_params;

    if ((err = snd_pcm_open(&capture_handle, card, SND_PCM_STREAM_CAPTURE, 0)) < 0) {
        fprintf(stderr, "cannot open audio device %s (%s)\n",
                card,
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "audio interface opened\n");
    }

    if ((err = snd_pcm_hw_params_malloc(&hw_params)) < 0) {
        fprintf(stderr, "cannot allocate hardware parameter structure (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "hw_params allocated\n");
    }

    if ((err = snd_pcm_hw_params_any(capture_handle, hw_params)) < 0)
    {
        fprintf(stderr, "cannot initialize hardware parameter structure (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "hw_params initialized\n");
    }

    if ((err = snd_pcm_hw_params_set_access(capture_handle, hw_params, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0)
    {
        fprintf(stderr, "cannot set access type (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "hw_params access set\n");
    }

    if ((err = snd_pcm_hw_params_set_format(capture_handle, hw_params, format)) < 0)
    {
        fprintf(stderr, "cannot set format (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "hw_params format set\n");
    }

    if ((err = snd_pcm_hw_params_set_rate(capture_handle, hw_params, rate, 0)) < 0) {
        fprintf(stderr, "cannot set sample rate (%s)\n",
                snd_strerror(err));
        return 1;
    }
    else {
        unsigned int read_rate;
        int read_dir;

        snd_pcm_hw_params_get_rate(hw_params, &read_rate, &read_dir);

        if (debug) {
            fprintf(stdout, "hw_params rate set: %d\n", read_rate);
        }
    }

    if ((err = snd_pcm_hw_params_set_channels(capture_handle, hw_params, channels)) < 0) {
        fprintf(stderr, "cannot set channel count (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "hw_params channels set:%d\n", channels);
    }

    if ((err = snd_pcm_hw_params(capture_handle, hw_params)) < 0) {
        fprintf(stderr, "cannot set parameters (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "hw_params set\n");
    }

    snd_pcm_hw_params_free(hw_params);

    if (debug) {
        fprintf(stdout, "hw_params freed\n");
    }

    if ((err = snd_pcm_prepare(capture_handle)) < 0)
    {
        fprintf(stderr, "cannot prepare audio interface for use (%s)\n",
                snd_strerror(err));
        return 1;
    }

    if (debug) {
        fprintf(stdout, "audio interface prepared\n");
    }

    return 0;
}

// (WebSocket implementation moved to ws_client.h / ws_client.cpp)

void close_alsa(int signum) {
    ws_client_cleanup();
    deinit_fft_vad();
    snd_pcm_drop(capture_handle);
    snd_pcm_close(capture_handle);
    exit(0);
}

/**
 * Simple RMS-based VAD on the current slice buffer.
 */
static float calculate_rms(int16_t *buffer, size_t length) {
    double sum = 0.0;
    for (size_t i = 0; i < length; i++) {
        double v = (double)buffer[i];
        sum += v * v;
    }
    double mean = sum / (double)length;
    double rms = sqrt(mean) / 32768.0;
    return (float)rms;
}

/**
 * Initialize FFT (kissfft) for VAD
 */
static int init_fft_vad() {
    if (fft_initialized) {
        return 0;
    }
    
    fft_cfg = kiss_fftr_alloc(FFT_SIZE, 0, NULL, NULL);
    if (fft_cfg == NULL) {
        fprintf(stderr, "Failed to allocate FFT configuration\n");
        return -1;
    }
    
    fft_initialized = true;
    if (use_debug) {
        fprintf(stdout, "FFT VAD initialized: FFT_SIZE=%d, FREQ_RANGE=%d-%dHz\n",
                FFT_SIZE, FFT_FREQ_MIN, FFT_FREQ_MAX);
    }
    return 0;
}

/**
 * Deinitialize FFT
 */
static void deinit_fft_vad() {
    if (fft_cfg != NULL) {
        kiss_fftr_free(fft_cfg);
        fft_cfg = NULL;
    }
    fft_initialized = false;
}

/**
 * Calculate FFT energy in human speech frequency band (300-3400 Hz)
 * Uses Hamming window and focuses on voice frequency range
 * Returns RMS of the power spectral density in the voice band
 */
static float calculate_fft_voice_energy(const int16_t *buffer, size_t length) {
    if (!fft_initialized || fft_cfg == NULL) {
        return 0.0f;
    }
    
    if (length < FFT_SIZE) {
        return 0.0f;
    }
    
    static kiss_fft_cpx fft_out[FFT_SIZE / 2 + 1];
    static float windowed[FFT_SIZE];
    
    // Apply Hamming window directly to int16_t data
    for (int i = 0; i < FFT_SIZE; i++) {
        float window = 0.54f - 0.46f * cosf(2.0f * (float)M_PI * i / (FFT_SIZE - 1));
        windowed[i] = (float)buffer[i] * window;
    }
    
    // Compute FFT
    kiss_fftr(fft_cfg, windowed, fft_out);
    
    // Calculate frequency bin indices for human speech range
    int sample_rate = EI_CLASSIFIER_FREQUENCY;
    int start_bin = (FFT_FREQ_MIN * FFT_SIZE) / sample_rate;
    int end_bin = (FFT_FREQ_MAX * FFT_SIZE) / sample_rate;
    
    // Limit to Nyquist frequency
    if (end_bin > FFT_SIZE / 2) {
        end_bin = FFT_SIZE / 2;
    }
    
    // Calculate average power in speech frequency band
    float sum_power = 0.0f;
    int bin_count = 0;
    
    for (int i = start_bin; i < end_bin; i++) {
        float real = fft_out[i].r;
        float imag = fft_out[i].i;
        sum_power += (real * real + imag * imag);
        bin_count++;
    }
    
    // Return RMS (root mean square) of the power spectral density
    // This normalizes by the number of bins, giving a stable value
    float avg_power = (bin_count > 0) ? (sum_power / (float)bin_count) : 0.0f;
    float rms = sqrtf(avg_power);
    
    return rms;
}

/**
 * Enhanced VAD: combines RMS + FFT frequency band analysis
 * Supports adaptive VAD and SNR-based VAD
 * Returns true if voice is detected
 */
static bool detect_voice_vad(int16_t *buffer, size_t length, float *rms_out, float *fft_energy_out) {
    // Calculate RMS
    float rms = calculate_rms(buffer, length);
    if (rms_out) *rms_out = rms;
    
    // Calculate FFT energy in voice band using raw int16_t data
    float fft_energy = calculate_fft_voice_energy(buffer, length);
    if (fft_energy_out) *fft_energy_out = fft_energy;
    
    // Apply exponential smoothing to FFT energy
    last_fft_energy = last_fft_energy * (1.0f - fft_smoothing_factor) + fft_energy * fft_smoothing_factor;
    
    // Update statistics
    vad_rms_avg = vad_rms_avg * 0.99f + rms * 0.01f;
    vad_fft_avg = vad_fft_avg * 0.99f + last_fft_energy * 0.01f;
    
    // Determine the effective RMS threshold
    float effective_rms_threshold = vad_rms_threshold;
    
    // Adaptive VAD: adjust threshold based on noise floor
    if (use_adaptive_vad && adaptive_vad_calibrated) {
        effective_rms_threshold = adaptive_noise_floor * adaptive_threshold_multiplier;
        if (effective_rms_threshold < vad_rms_threshold) {
            effective_rms_threshold = vad_rms_threshold;  // Minimum threshold
        }
    }
    
    // SNR-based VAD: track noise floor and compute SNR
    float current_snr = 0.0f;
    if (use_snr_vad) {
        // Update noise floor with smoothing
        if (rms < snr_noise_floor * 1.5f) {
            snr_noise_floor = snr_noise_floor * (1.0f - snr_smoothing) + rms * snr_smoothing;
        }
        
        // Calculate SNR
        if (snr_noise_floor > 0.0001f) {
            current_snr = rms / snr_noise_floor;
        }
    }
    
    // VAD logic
    bool rms_detected = (rms >= effective_rms_threshold);
    bool fft_detected = (last_fft_energy >= fft_energy_threshold);
    bool snr_detected = (current_snr >= snr_threshold);
    
    if (rms_detected) vad_rms_triggers++;
    if (fft_detected) vad_fft_triggers++;
    
    bool voice_detected = false;
    
    if (use_snr_vad) {
        // SNR-based: require either RMS or good SNR
        voice_detected = rms_detected || (snr_detected && rms > vad_rms_threshold * 0.5f);
    } else if (use_fft_vad) {
        // Combined RMS + FFT
        voice_detected = rms_detected || fft_detected;
    } else {
        // RMS only
        voice_detected = rms_detected;
    }
    
    return voice_detected;
}

/**
 * Classify the current buffer
 */
void classify_current_buffer() {
    // write the WAV file for debug purposes...
    if (use_debug) {
        char filename[128] = { 0 };

        static int classify_counter = 0;
        struct stat st = { 0 };
        if (stat("out", &st) == -1) {
            mkdir("out", 0700);
        }

        uint32_t wavFreq = EI_CLASSIFIER_FREQUENCY;
        uint32_t fileSize = 44 + (EI_CLASSIFIER_RAW_SAMPLE_COUNT * sizeof(int16_t));
        uint32_t dataSize = (EI_CLASSIFIER_RAW_SAMPLE_COUNT * sizeof(int16_t));
        uint32_t srBpsC8 = (wavFreq * 16 * 1) / 8;

        uint8_t wav_header[44] = {
            0x52, 0x49, 0x46, 0x46, // RIFF
            (uint8_t)(fileSize & 0xff), (uint8_t)((fileSize >> 8) & 0xff), (uint8_t)((fileSize >> 16) & 0xff), (uint8_t)((fileSize >> 24) & 0xff),
            0x57, 0x41, 0x56, 0x45, // WAVE
            0x66, 0x6d, 0x74, 0x20, // fmt
            0x10, 0x00, 0x00, 0x00, // length of format data
            0x01, 0x00, // type of format (1=PCM)
            0x01, 0x00, // number of channels
            (uint8_t)(wavFreq & 0xff), (uint8_t)((wavFreq >> 8) & 0xff), (uint8_t)((wavFreq >> 16) & 0xff), (uint8_t)((wavFreq >> 24) & 0xff),
            (uint8_t)(srBpsC8 & 0xff), (uint8_t)((srBpsC8 >> 8) & 0xff), (uint8_t)((srBpsC8 >> 16) & 0xff), (uint8_t)((srBpsC8 >> 24) & 0xff),
            0x02, 0x00, 0x10, 0x00,
            0x64, 0x61, 0x74, 0x61, // data
            (uint8_t)(dataSize & 0xff), (uint8_t)((dataSize >> 8) & 0xff), (uint8_t)((dataSize >> 16) & 0xff), (uint8_t)((dataSize >> 24) & 0xff),
        };

        snprintf(filename, 128, "out/data.%d.wav", ++classify_counter);

        FILE *f = fopen(filename, "w+");
        if (!f) {
            printf("Failed to create file '%s'\n", filename);
            return;
        }
        fwrite(wav_header, 1, 44, f);
        fwrite(classifier_buffer, 2, EI_CLASSIFIER_RAW_SAMPLE_COUNT, f);
        fclose(f);
    }

    // classify the current buffer and print the results
    signal_t signal;
    signal.total_length = EI_CLASSIFIER_SLICE_SIZE;
    signal.get_data = &microphone_audio_signal_get_data;
    ei_impulse_result_t result = { 0 };

    EI_IMPULSE_ERROR r = run_classifier_continuous(&signal, &result, use_debug, true);
    if (r != EI_IMPULSE_OK) {
        printf("ERR: Failed to run classifier (%d)\n", r);
        return;
    }

    if (use_debug) {
        // Print full results in debug mode
        ei_print_results(&ei_default_impulse, &result);
    }

    // Only print when VAD says "voice" and wake word is detected
    if (!last_vad) {
        return;
    }

    float wake_score = 0.0f;
    for (size_t ix = 0; ix < EI_CLASSIFIER_LABEL_COUNT; ix++) {
        if (strcmp(result.classification[ix].label, wake_label) == 0) {
            wake_score = result.classification[ix].value;
            break;
        }
    }

    if (wake_score >= wake_threshold) {
        const float slice_ms = ((float)EI_CLASSIFIER_SLICE_SIZE * 1000.0f) / (float)EI_CLASSIFIER_FREQUENCY;
        uint32_t cooldown_slices = 1;
        if (slice_ms > 0.0f) {
            cooldown_slices = (uint32_t)ceilf((float)wake_cooldown_ms / slice_ms);
        }

        if (last_wake_slice == (uint64_t)-1 || (slice_counter - last_wake_slice) >= cooldown_slices) {
            last_wake_slice = slice_counter;
            printf("[%6.2fs] Wake word detected: %s (score=%.3f, rms=%.4f, fft=%.2f)\n", 
                   (float)slice_counter * EI_CLASSIFIER_SLICE_SIZE / (float)EI_CLASSIFIER_FREQUENCY,
                   wake_label, wake_score, last_vad_rms, last_fft_energy);

            // Publish the real confidence for the streaming sender
            g_wake_confidence.store(wake_score);

            // Trigger voice client if enabled
            if (use_voice_client && !voice_client_triggered) {
                voice_client_triggered = true;
                g_stream_silence_slices = 0;
                printf("[%6.2fs] Starting post-wake recording (up to %d seconds, early-end on silence)...\n",
                       (float)slice_counter * EI_CLASSIFIER_SLICE_SIZE / (float)EI_CLASSIFIER_FREQUENCY,
                       record_after_wake_sec);
            }
        }
    }
}

/**
 * @brief      main function. Runs the inferencing loop.
 */
int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("Usage: %s <device> [options]\n", argv[0]);
        printf("\n");
        printf("Available recording devices (plughw:X,Y):\n");
        printf("  plughw:1,0 - HDA Analog (default microphone jack)\n");
        printf("  plughw:1,6 - DMIC (digital microphone)\n");
        printf("  plughw:1,7 - DMIC16kHz (16kHz digital microphone, recommended for this model)\n");
        printf("\n");
        printf("To list all devices, run: arecord -l\n");
        printf("\n");
        printf("Options:\n");
        printf("  --debug              Enable debug mode (print features, save WAV files)\n");
        printf("  --wake-label <name>  Wake word label to detect (default: heymiaomiao)\n");
        printf("  --wake-threshold <0-1>  Confidence threshold (default: 0.6)\n");
        printf("  --vad-threshold <0-1>  RMS VAD threshold (default: 0.01)\n");
        printf("  --cooldown-ms <ms>   Cooldown between detections (default: 1000)\n");
        printf("\n");
        printf("FFT VAD options:\n");
        printf("  --no-fft-vad        Disable FFT-based VAD, use RMS only\n");
        printf("  --fft-threshold <val> FFT energy threshold (default: 8000)\n");
        printf("  --fft-smoothing <0-1> FFT smoothing factor (default: 0.01)\n");
        printf("\n");
        printf("Adaptive VAD options:\n");
        printf("  --adaptive-vad     Enable adaptive VAD (auto-calibrates noise floor)\n");
        printf("  --adaptive-multiplier <val> Threshold = noise_floor * multiplier (default: 3.0)\n");
        printf("\n");
        printf("SNR-based VAD options:\n");
        printf("  --snr-vad          Enable SNR-based VAD (detects based on signal-to-noise ratio)\n");
        printf("  --snr-threshold <val> Minimum SNR to trigger (default: 3.0)\n");
        printf("\n");
        printf("Audio options:\n");
        printf("  --gain <val>       Apply software gain to input (default: 1.0, e.g., 2.0 = 2x)\n");
        printf("\n");
        printf("Voice client options:\n");
        printf("  --voice-client     Enable voice client (send audio to server after wake)\n");
        printf("  --record-duration <sec> Recording duration after wake (default: 3 seconds)\n");
        printf("\n");
        printf("Example:\n");
        printf("  %s plughw:1,7 --wake-label heymiaomiao --wake-threshold 0.85\n", argv[0]);
        exit(1);
    }

    card = argv[1];

    for (int ix = 2; ix < argc; ix++) {
        if (strcmp(argv[ix], "--debug") == 0) {
            printf("Enabling debug mode\n");
            use_debug = true;
        }
        else if (strcmp(argv[ix], "--wake-label") == 0 && ix + 1 < argc) {
            wake_label = argv[++ix];
        }
        else if (strcmp(argv[ix], "--wake-threshold") == 0 && ix + 1 < argc) {
            wake_threshold = (float)atof(argv[++ix]);
        }
        else if (strcmp(argv[ix], "--vad-threshold") == 0 && ix + 1 < argc) {
            vad_rms_threshold = (float)atof(argv[++ix]);
        }
        else if (strcmp(argv[ix], "--cooldown-ms") == 0 && ix + 1 < argc) {
            wake_cooldown_ms = (uint32_t)atoi(argv[++ix]);
        }
        else if (strcmp(argv[ix], "--no-fft-vad") == 0) {
            use_fft_vad = false;
            printf("FFT VAD disabled, using RMS-only detection\n");
        }
        else if (strcmp(argv[ix], "--fft-threshold") == 0 && ix + 1 < argc) {
            fft_energy_threshold = (float)atof(argv[++ix]);
            printf("FFT energy threshold set to %.2f\n", fft_energy_threshold);
        }
        else if (strcmp(argv[ix], "--fft-smoothing") == 0 && ix + 1 < argc) {
            fft_smoothing_factor = (float)atof(argv[++ix]);
            printf("FFT smoothing factor set to %.4f\n", fft_smoothing_factor);
        }
        else if (strcmp(argv[ix], "--adaptive-vad") == 0) {
            use_adaptive_vad = true;
            use_fft_vad = false;
            printf("Adaptive VAD enabled\n");
        }
        else if (strcmp(argv[ix], "--adaptive-multiplier") == 0 && ix + 1 < argc) {
            adaptive_threshold_multiplier = (float)atof(argv[++ix]);
            printf("Adaptive threshold multiplier set to %.2f\n", adaptive_threshold_multiplier);
        }
        else if (strcmp(argv[ix], "--snr-vad") == 0) {
            use_snr_vad = true;
            use_fft_vad = false;
            printf("SNR-based VAD enabled\n");
        }
        else if (strcmp(argv[ix], "--snr-threshold") == 0 && ix + 1 < argc) {
            snr_threshold = (float)atof(argv[++ix]);
            printf("SNR threshold set to %.2f\n", snr_threshold);
        }
        else if (strcmp(argv[ix], "--gain") == 0 && ix + 1 < argc) {
            audio_gain = (float)atof(argv[++ix]);
            use_audio_gain = true;
            printf("Audio gain set to %.2fx\n", audio_gain);
        }
        else if (strcmp(argv[ix], "--voice-client") == 0) {
            use_voice_client = true;
            printf("Voice client enabled\n");
        }
        else if (strcmp(argv[ix], "--record-duration") == 0 && ix + 1 < argc) {
            record_after_wake_sec = atoi(argv[++ix]);
            printf("Record duration after wake: %d seconds\n", record_after_wake_sec);
        }
    }


    // Initialize WebSocket client if voice client is enabled
    if (use_voice_client) {
        ws_client_init(ws_server_url);
    }

    if (init_alsa(use_debug) != 0) {
        exit(1);
    }

    // Initialize FFT-based VAD
    if (init_fft_vad() != 0) {
        fprintf(stderr, "Warning: Failed to initialize FFT VAD, falling back to RMS-only\n");
        use_fft_vad = false;
    }

    ::signal(SIGINT, close_alsa);

    run_classifier_init();

    // Freeform models need to reserve their own memory. Set it up (see inc/freeform_output_helper.h)
    freeform_outputs_init(&ei_default_impulse);

    printf("VAD Configuration:\n");
    printf("  RMS threshold: %.4f\n", vad_rms_threshold);
    printf("  Mode: ");
    if (use_adaptive_vad) {
        printf("Adaptive VAD\n");
    } else if (use_snr_vad) {
        printf("SNR-based VAD\n");
    } else if (use_fft_vad) {
        printf("FFT + RMS\n");
    } else {
        printf("RMS only\n");
    }
    if (use_adaptive_vad) {
        printf("  Adaptive multiplier: %.2f\n", adaptive_threshold_multiplier);
    }
    if (use_snr_vad) {
        printf("  SNR threshold: %.2f\n", snr_threshold);
    }
    if (use_audio_gain) {
        printf("  Audio gain: %.2fx\n", audio_gain);
    }
    printf("Wake word: '%s' (threshold: %.2f)\n\n", wake_label, wake_threshold);

    // Adaptive VAD calibration
    if (use_adaptive_vad) {
        printf("Calibrating adaptive VAD (please remain silent for 3 seconds)...\n");
        float calibration_sum = 0.0f;
        for (uint32_t i = 0; i < ADAPTIVE_CALIBRATION_COUNT; i++) {
            int x = snd_pcm_readi(capture_handle, classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE);
            if (x != EI_CLASSIFIER_SLICE_SIZE) {
                printf("Failed to read audio data during calibration (%d)\n", x);
                deinit_fft_vad();
                return 1;
            }
            float calib_rms = calculate_rms(classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE);
            calibration_sum += calib_rms;
            
            if (i % 25 == 0) {
                printf("  Calibration progress: %lu%%\n", (unsigned long)(i * 100 / ADAPTIVE_CALIBRATION_COUNT));
            }
        }
        adaptive_noise_floor = calibration_sum / (float)ADAPTIVE_CALIBRATION_COUNT;
        adaptive_vad_calibrated = true;
        printf("Calibration complete. Noise floor: %.4f, Adaptive threshold: %.4f\n", 
               adaptive_noise_floor, adaptive_noise_floor * adaptive_threshold_multiplier);
    }

    // SNR VAD initialization
    if (use_snr_vad) {
        printf("Calibrating SNR VAD (measuring noise floor for 2 seconds)...\n");
        float calibration_sum = 0.0f;
        for (uint32_t i = 0; i < 50; i++) {
            int x = snd_pcm_readi(capture_handle, classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE);
            if (x != EI_CLASSIFIER_SLICE_SIZE) {
                printf("Failed to read audio data during SNR calibration (%d)\n", x);
                deinit_fft_vad();
                return 1;
            }
            float calib_rms = calculate_rms(classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE);
            calibration_sum += calib_rms;
        }
        snr_noise_floor = calibration_sum / 50.0f;
        printf("SNR calibration complete. Noise floor: %.4f\n", snr_noise_floor);
    }

    while (1) {
        int x = snd_pcm_readi(capture_handle, classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE);
        if (x != EI_CLASSIFIER_SLICE_SIZE) {
            // Handle recoverable ALSA errors (buffer underrun/overrun)
            if (x == -EPIPE) {
                snd_pcm_drop(capture_handle);
                snd_pcm_prepare(capture_handle);
                continue;
            } else if (x == -EAGAIN) {
                usleep(1000);
                continue;
            }
            printf("Failed to read audio data (%d)\n", x);
            deinit_fft_vad();
            return 1;
        }

        // Apply software gain if enabled
        if (use_audio_gain && audio_gain != 1.0f) {
            for (size_t i = 0; i < EI_CLASSIFIER_SLICE_SIZE; i++) {
                float sample = (float)classifier_slice_buffer[i] * audio_gain;
                // Clamp to int16 range
                if (sample > 32767.0f) sample = 32767.0f;
                else if (sample < -32768.0f) sample = -32768.0f;
                classifier_slice_buffer[i] = (int16_t)sample;
            }
        }

        // Use enhanced VAD (RMS + FFT)
        float fft_energy = 0.0f;
        last_vad = detect_voice_vad(classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE, &last_vad_rms, &fft_energy);
        last_fft_energy = fft_energy;

        // Print VAD statistics every 100 slices
        if (use_debug && slice_counter % 100 == 0 && slice_counter > 0) {
            printf("[VAD Stats slice=%lu] rms=%.4f fft=%.2f rms_avg=%.4f fft_avg=%.2f rms_trig=%lu fft_trig=%lu\n",
                   (unsigned long)slice_counter,
                   last_vad_rms, last_fft_energy,
                   vad_rms_avg, vad_fft_avg,
                   (unsigned long)vad_rms_triggers, (unsigned long)vad_fft_triggers);
        }

        // so let's say we have a 16000 element classifier_buffer
        // then we want to move 4000..16000 to position 0..12000
        // and fill 12000..16000 with the data from classifier_slice_buffer
        // (this is only used to write full second length audio files in debug mode,
        //  the actual inference is done just on the slice)

        // 1. roll -EI_CLASSIFIER_SLICE_SIZE here
        numpy::roll(classifier_buffer, EI_CLASSIFIER_RAW_SAMPLE_COUNT, -EI_CLASSIFIER_SLICE_SIZE);

        // 2. copy slice buffer to the end
        const size_t classifier_buffer_offset = EI_CLASSIFIER_RAW_SAMPLE_COUNT - EI_CLASSIFIER_SLICE_SIZE;
        memcpy(classifier_buffer + classifier_buffer_offset, classifier_slice_buffer, EI_CLASSIFIER_SLICE_SIZE * sizeof(int16_t));

        // 3. and classify!
        classify_current_buffer();
        
        // Handle voice client: stream live PCM chunks to the server
        if (use_voice_client && voice_client_triggered) {
            static int record_remaining_slices = 0;
            static int slices_sent = 0;
            static std::string session_device_id;

            if (record_remaining_slices == 0) {
                // First slice of a new session: open the streaming connection.
                int total_slices = record_after_wake_sec * EI_CLASSIFIER_FREQUENCY / EI_CLASSIFIER_SLICE_SIZE;
                record_remaining_slices = total_slices;
                slices_sent = 0;
                g_stream_silence_slices = 0;
                session_device_id = ws_device_id;

                bool expected = false;
                if (!g_ws_thread_running.compare_exchange_strong(expected, true)) {
                    // Another transmission in progress, drop this wake
                    printf("[VoiceClient] Skipping - transmission in progress\n");
                    voice_client_triggered = false;
                    record_remaining_slices = 0;
                } else {
                    float conf = g_wake_confidence.load();
                    int total_samples = total_slices * EI_CLASSIFIER_SLICE_SIZE;
                    if (!ws_session_begin(conf, total_samples, session_device_id)) {
                        printf("[VoiceClient] Failed to open streaming session\n");
                        g_ws_thread_running.store(false);
                        voice_client_triggered = false;
                        record_remaining_slices = 0;
                    } else {
                        printf("[VoiceClient] Streaming %d slices (up to %d s, early-end on %d silent slices)...\n",
                               total_slices, record_after_wake_sec, STREAM_VAD_SILENCE_SLICES);
                    }
                }
            }

            if (record_remaining_slices > 0) {
                // Stream this slice's PCM as a binary frame
                if (ws_session_send_audio((const uint8_t*)classifier_slice_buffer,
                                          EI_CLASSIFIER_SLICE_SIZE * sizeof(int16_t))) {
                    slices_sent++;
                } else {
                    printf("[VoiceClient] Stream send failed, aborting\n");
                    ws_session_abort();
                    g_ws_thread_running.store(false);
                    voice_client_triggered = false;
                    record_remaining_slices = 0;
                }

                // Trailing-silence detection (skip until we have a minimum
                // amount of audio, so wake-word tail doesn't trigger early end)
                // ponytail: RMS-only trailing silence, swap to MAE+ZCR if
                // noise (fan/hum) keeps RMS above threshold in silence
                if (slices_sent > STREAM_VAD_MIN_SLICES) {
                    if (last_vad_rms < vad_rms_threshold) {
                        g_stream_silence_slices++;
                    } else {
                        g_stream_silence_slices = 0;
                    }
                }

                record_remaining_slices--;

                bool early_end = (slices_sent > STREAM_VAD_MIN_SLICES) &&
                                 (g_stream_silence_slices >= STREAM_VAD_SILENCE_SLICES);
                bool max_reached = (record_remaining_slices == 0);

                if (early_end || max_reached) {
                    if (early_end) {
                        printf("[VoiceClient] Trailing silence detected, ending early after %d slices\n",
                               slices_sent);
                    } else {
                        printf("[VoiceClient] Max duration reached, ending stream after %d slices\n",
                               slices_sent);
                    }

                    // End on a detached thread so the server's slower-than-us
                    // Whisper+LLM pipeline doesn't stall audio capture.
                    std::string dev = session_device_id;
                    std::thread end_thread([dev]() {
                        WsResult ws_result = ws_session_end();
                        if (ws_result.success) {
                            printf("[VoiceClient] Audio sent successfully!\n");
                        } else {
                            printf("[VoiceClient] Audio send failed\n");
                        }
                        g_ws_thread_running.store(false);
                    });
                    end_thread.detach();

                    voice_client_triggered = false;
                    record_remaining_slices = 0;
                }
            }
        }
        
        slice_counter++;
    }

    close_alsa(0);
}

/**
 * Get data from the classifier buffer
 */
int microphone_audio_signal_get_data(size_t offset, size_t length, float *out_ptr) {
    return numpy::int16_to_float(classifier_slice_buffer + offset, out_ptr, length);
}

#if !defined(EI_CLASSIFIER_SENSOR) || EI_CLASSIFIER_SENSOR != EI_CLASSIFIER_SENSOR_MICROPHONE
#error "Invalid model for current sensor."
#endif
