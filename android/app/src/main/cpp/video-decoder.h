// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_JNI_VIDEO_DECODER_H
#define CHIAKI_JNI_VIDEO_DECODER_H

#include <jni.h>

#include <chiaki/thread.h>
#include <chiaki/log.h>

#include <stdatomic.h>

typedef struct AMediaCodec AMediaCodec;
typedef struct ANativeWindow ANativeWindow;

typedef struct android_chiaki_video_decoder_t
{
	ChiakiLog *log;
	ChiakiMutex codec_mutex;
	AMediaCodec *codec;
	ANativeWindow *window;
	uint64_t timestamp_cur;
	ChiakiThread output_thread;
	bool shutdown_output;
	int32_t target_width;
	int32_t target_height;
	ChiakiCodec target_codec;
	// Stats for the in-stream HUD, written by the output thread and read from Java
	atomic_uint frames_input;      // frames handed to the decoder (pacing log)
	atomic_uint input_late;        // frames that arrived over 25 ms after the previous one
	atomic_uint input_max_gap_us;  // longest gap between arriving frames
	int64_t input_last_us;         // network thread only
	atomic_uint input_waits;       // frames that had to wait for a free decoder input buffer
	atomic_uint input_wait_max_us; // longest such wait
	atomic_uint input_failed;      // frames dropped because no input buffer came free
	atomic_uint frames_rendered; // total frames handed to the screen since the session started
	atomic_int out_width;
	atomic_int out_height;
} AndroidChiakiVideoDecoder;

ChiakiErrorCode android_chiaki_video_decoder_init(AndroidChiakiVideoDecoder *decoder, ChiakiLog *log, int32_t target_width, int32_t target_height, ChiakiCodec codec);
void android_chiaki_video_decoder_fini(AndroidChiakiVideoDecoder *decoder);
void android_chiaki_video_decoder_set_surface(AndroidChiakiVideoDecoder *decoder, JNIEnv *env, jobject surface);
bool android_chiaki_video_decoder_video_sample(uint8_t *buf, size_t buf_size, int32_t frames_lost, bool frame_recovered, void *user);

#endif