// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "video-decoder.h"

#include <jni.h>

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <android/native_window_jni.h>

#include <string.h>
#include <time.h>
#include <dlfcn.h>

#define INPUT_BUFFER_TIMEOUT_MS 10

static void *android_chiaki_video_decoder_output_thread_func(void *user);

ChiakiErrorCode android_chiaki_video_decoder_init(AndroidChiakiVideoDecoder *decoder, ChiakiLog *log, int32_t target_width, int32_t target_height, ChiakiCodec codec)
{
	decoder->log = log;
	decoder->codec = NULL;
	decoder->timestamp_cur = 0;
	decoder->target_width = target_width;
	decoder->target_height = target_height;
	decoder->target_codec = codec;
	decoder->shutdown_output = false;
	atomic_init(&decoder->frames_rendered, 0);
	atomic_init(&decoder->frames_input, 0);
	atomic_init(&decoder->input_waits, 0);
	atomic_init(&decoder->input_wait_max_us, 0);
	atomic_init(&decoder->input_failed, 0);
	atomic_init(&decoder->input_late, 0);
	atomic_init(&decoder->input_max_gap_us, 0);
	decoder->input_last_us = 0;
	atomic_init(&decoder->out_width, 0);
	atomic_init(&decoder->out_height, 0);
	return chiaki_mutex_init(&decoder->codec_mutex, false);
}

static void kill_decoder(AndroidChiakiVideoDecoder *decoder)
{
	chiaki_mutex_lock(&decoder->codec_mutex);
	decoder->shutdown_output = true;
	ssize_t codec_buf_index = AMediaCodec_dequeueInputBuffer(decoder->codec, 1000);
	if(codec_buf_index >= 0)
	{
		CHIAKI_LOGI(decoder->log, "Video Decoder sending EOS buffer");
		AMediaCodec_queueInputBuffer(decoder->codec, (size_t)codec_buf_index, 0, 0, decoder->timestamp_cur++, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
		AMediaCodec_stop(decoder->codec);
		chiaki_mutex_unlock(&decoder->codec_mutex);
		chiaki_thread_join(&decoder->output_thread, NULL);
	}
	else
	{
		CHIAKI_LOGE(decoder->log, "Failed to get input buffer for shutting down Video Decoder!");
		AMediaCodec_stop(decoder->codec);
		chiaki_mutex_unlock(&decoder->codec_mutex);
	}
	AMediaCodec_delete(decoder->codec);
	decoder->codec = NULL;
	decoder->shutdown_output = false;
}

void android_chiaki_video_decoder_fini(AndroidChiakiVideoDecoder *decoder)
{
	if(decoder->codec)
		kill_decoder(decoder);
	chiaki_mutex_fini(&decoder->codec_mutex);
}

void android_chiaki_video_decoder_set_surface(AndroidChiakiVideoDecoder *decoder, JNIEnv *env, jobject surface)
{
	chiaki_mutex_lock(&decoder->codec_mutex);

	if(!surface)
	{
		if(decoder->codec)
		{
			kill_decoder(decoder);
			CHIAKI_LOGI(decoder->log, "Decoder shut down after surface was removed");
		}
		return;
	}

	if(decoder->codec)
	{
#if __ANDROID_API__ >= 23
		CHIAKI_LOGI(decoder->log, "Video decoder already initialized, swapping surface");
		ANativeWindow *new_window = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
		AMediaCodec_setOutputSurface(decoder->codec, new_window);
		ANativeWindow_release(decoder->window);
		decoder->window = new_window;
#else
		CHIAKI_LOGE(decoder->log, "Video Decoder already initialized");
#endif
		goto beach;
	}

	decoder->window = ANativeWindow_fromSurface(env, surface);

	const char *mime = chiaki_codec_is_h265(decoder->target_codec) ? "video/hevc" : "video/avc";
	CHIAKI_LOGI(decoder->log, "Initializing decoder with mime %s", mime);

	decoder->codec = AMediaCodec_createDecoderByType(mime);
	if(!decoder->codec)
	{
		CHIAKI_LOGE(decoder->log, "Failed to create AMediaCodec for mime type %s", mime);
		goto error_surface;
	}

	AMediaFormat *format = AMediaFormat_new();
	AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, mime);
	AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, decoder->target_width);
	AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, decoder->target_height);
	// Show each frame as soon as it is decoded. Without this many TV decoders hold back several frames.
	AMediaFormat_setInt32(format, "low-latency", 1);                          // Android 11+ (KEY_LOW_LATENCY)
	AMediaFormat_setInt32(format, "priority", 0);                             // realtime
	AMediaFormat_setInt32(format, "vendor.rtc-ext-dec-low-latency.enable", 1); // Qualcomm
	AMediaFormat_setInt32(format, "vendor.low-latency.enable", 1);            // MediaTek / others
	AMediaFormat_setInt32(format, "vdec-lowlatency", 1);                      // Amlogic / Realtek

	media_status_t r = AMediaCodec_configure(decoder->codec, format, decoder->window, NULL, 0);
	if(r != AMEDIA_OK)
	{
		CHIAKI_LOGE(decoder->log, "AMediaCodec_configure() failed: %d", (int)r);
		AMediaFormat_delete(format);
		goto error_codec;
	}

	r = AMediaCodec_start(decoder->codec);
	AMediaFormat_delete(format);
	if(r != AMEDIA_OK)
	{
		CHIAKI_LOGE(decoder->log, "AMediaCodec_start() failed: %d", (int)r);
		goto error_codec;
	}

	// Which decoder Android picked: a software one (c2.android.* / OMX.google.*) can't keep up with 1080p60 on a TV
	{
		typedef media_status_t (*GetNameFn)(AMediaCodec *, char **);
		typedef void (*ReleaseNameFn)(AMediaCodec *, char *);
		GetNameFn get_name = (GetNameFn)dlsym(RTLD_DEFAULT, "AMediaCodec_getName"); // Android 9+
		ReleaseNameFn release_name = (ReleaseNameFn)dlsym(RTLD_DEFAULT, "AMediaCodec_releaseName");
		char *name = NULL;
		if(get_name && get_name(decoder->codec, &name) == AMEDIA_OK && name)
		{
			CHIAKI_LOGI(decoder->log, "Video decoder: %s", name);
			if(release_name)
				release_name(decoder->codec, name);
		}
	}

	ChiakiErrorCode err = chiaki_thread_create(&decoder->output_thread, android_chiaki_video_decoder_output_thread_func, decoder);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		CHIAKI_LOGE(decoder->log, "Failed to create output thread for AMediaCodec");
		goto error_codec;
	}

	goto beach;

error_codec:
	AMediaCodec_delete(decoder->codec);
	decoder->codec = NULL;

error_surface:
	ANativeWindow_release(decoder->window);
	decoder->window = NULL;

beach:
	chiaki_mutex_unlock(&decoder->codec_mutex);
}

bool android_chiaki_video_decoder_video_sample(uint8_t *buf, size_t buf_size, int32_t frames_lost, bool frame_recovered, void *user)
{
	bool r = true;
	AndroidChiakiVideoDecoder *decoder = user;
	chiaki_mutex_lock(&decoder->codec_mutex);

	if(!decoder->codec)
	{
		CHIAKI_LOGE(decoder->log, "Received video data, but decoder is not initialized!");
		goto beach;
	}

	atomic_fetch_add(&decoder->frames_input, 1);
	{
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		int64_t now_us = (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
		if(decoder->input_last_us)
		{
			int64_t gap = now_us - decoder->input_last_us;
			if(gap > 25000) atomic_fetch_add(&decoder->input_late, 1);
			if(gap > (int64_t)atomic_load(&decoder->input_max_gap_us)) atomic_store(&decoder->input_max_gap_us, (unsigned int)gap);
		}
		decoder->input_last_us = now_us;
	}
	while(buf_size > 0)
	{
		ssize_t codec_buf_index = AMediaCodec_dequeueInputBuffer(decoder->codec, 0);
		if(codec_buf_index < 0)
		{
			// No free input buffer: wait, but measure it (this is the network thread)
			struct timespec t0, t1;
			clock_gettime(CLOCK_MONOTONIC, &t0);
			codec_buf_index = AMediaCodec_dequeueInputBuffer(decoder->codec, INPUT_BUFFER_TIMEOUT_MS * 1000);
			clock_gettime(CLOCK_MONOTONIC, &t1);
			unsigned int waited = (unsigned int)((t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000);
			atomic_fetch_add(&decoder->input_waits, 1);
			if(waited > atomic_load(&decoder->input_wait_max_us))
				atomic_store(&decoder->input_wait_max_us, waited);
		}
		if(codec_buf_index < 0)
		{
			atomic_fetch_add(&decoder->input_failed, 1);
			CHIAKI_LOGE(decoder->log, "Failed to get input buffer");
			r = false;
			goto beach;
		}

		size_t codec_buf_size;
		uint8_t *codec_buf = AMediaCodec_getInputBuffer(decoder->codec, (size_t)codec_buf_index, &codec_buf_size);
		size_t codec_sample_size = buf_size;
		if(codec_sample_size > codec_buf_size)
		{
			//CHIAKI_LOGD(decoder->log, "Sample is bigger than buffer, splitting");
			codec_sample_size = codec_buf_size;
		}
		memcpy(codec_buf, buf, codec_sample_size);
		media_status_t r = AMediaCodec_queueInputBuffer(decoder->codec, (size_t)codec_buf_index, 0, codec_sample_size, decoder->timestamp_cur++, 0); // timestamp just raised by 1 for maximum realtime
		if(r != AMEDIA_OK)
		{
			CHIAKI_LOGE(decoder->log, "AMediaCodec_queueInputBuffer() failed: %d", (int)r);
		}
		buf += codec_sample_size;
		buf_size -= codec_sample_size;

	}

beach:
	chiaki_mutex_unlock(&decoder->codec_mutex);
	return r;
}

static void *android_chiaki_video_decoder_output_thread_func(void *user)
{
	AndroidChiakiVideoDecoder *decoder = user;

	// Frame pacing log: how evenly frames reach the screen (a 60 fps stream should be ~16.7 ms apart)
	int64_t pace_last_us = 0, pace_start_us = 0, pace_max_gap = 0;
	int pace_frames = 0, pace_late = 0, pace_very_late = 0;

	while(1)
	{
		AMediaCodecBufferInfo info;
		ssize_t status = AMediaCodec_dequeueOutputBuffer(decoder->codec, &info, -1);
		if(status >= 0)
		{
			AMediaCodec_releaseOutputBuffer(decoder->codec, (size_t)status, info.size != 0);
			if(info.size != 0)
			{
				atomic_fetch_add(&decoder->frames_rendered, 1);
				struct timespec ts;
				clock_gettime(CLOCK_MONOTONIC, &ts);
				int64_t now_us = (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
				if(pace_last_us)
				{
					int64_t gap = now_us - pace_last_us;
					if(gap > pace_max_gap) pace_max_gap = gap;
					if(gap > 25000) pace_late++;
					if(gap > 50000) pace_very_late++;
				}
				else
					pace_start_us = now_us;
				pace_last_us = now_us;
				if(++pace_frames >= 600)
				{
					CHIAKI_LOGI(decoder->log, "Video pacing: %d frames in %.2f s, longest gap %d ms, %d gaps over 25 ms, %d over 50 ms; "
						"%u frames in (%u arrived over 25 ms late, longest gap %u ms), %u waited for an input buffer (longest %u ms), %u dropped",
						pace_frames, (now_us - pace_start_us) / 1e6, (int)(pace_max_gap / 1000), pace_late, pace_very_late,
						atomic_exchange(&decoder->frames_input, 0), atomic_exchange(&decoder->input_late, 0),
						atomic_exchange(&decoder->input_max_gap_us, 0) / 1000, atomic_exchange(&decoder->input_waits, 0),
						atomic_exchange(&decoder->input_wait_max_us, 0) / 1000, atomic_exchange(&decoder->input_failed, 0));
					pace_frames = 0; pace_late = 0; pace_very_late = 0; pace_max_gap = 0; pace_start_us = now_us;
				}
			}
			if(info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)
			{
				CHIAKI_LOGI(decoder->log, "AMediaCodec reported EOS");
				break;
			}
		}
		else if(status == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
		{
			AMediaFormat *format = AMediaCodec_getOutputFormat(decoder->codec);
			if(format)
			{
				int32_t w = 0, h = 0;
				AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &w);
				AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &h);
				atomic_store(&decoder->out_width, w);
				atomic_store(&decoder->out_height, h);
				CHIAKI_LOGI(decoder->log, "Video decoder output format: %dx%d", (int)w, (int)h);
				AMediaFormat_delete(format);
			}
		}
		else
		{
			chiaki_mutex_lock(&decoder->codec_mutex);
			bool shutdown = decoder->shutdown_output;
			chiaki_mutex_unlock(&decoder->codec_mutex);
			if(shutdown)
			{
				CHIAKI_LOGI(decoder->log, "Video Decoder Output Thread detected shutdown after reported error");
				break;
			}
		}
	}

	CHIAKI_LOGI(decoder->log, "Video Decoder Output Thread exiting");

	return NULL;
}