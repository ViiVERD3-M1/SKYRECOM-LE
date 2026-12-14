/* SKYRECOM LE — LGPL-2.1 FFmpeg WMAv2/WMAv1/WMAPro Decoder Backend for FAudio
 * Implements FAudio's HAVE_WMADEC contract (FAudio_WMADEC_init, FAudio_WMADEC_free,
 * FAudio_WMADEC_end_buffer, decode_wma) dynamically linked against libavcodec.so + libavutil.so.
 */

#include "FAudio_internal.h"

#ifdef HAVE_WMADEC

#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define WMADEC_NEON 1
#endif

struct FAudioWMADEC
{
	AVCodecContext *ctx;
	AVPacket *pkt;
	AVFrame *frame;

	uint8_t *pkt_buf;          /* Reusable aligned packet buffer (zero malloc per packet!) */
	size_t pkt_cap;

	float *output_buf;
	size_t base_sample;        /* absolute sample index corresponding to output_buf[0] */
	size_t output_floats;      /* decoded float samples currently in output_buf */
	size_t output_cap_floats;  /* allocated capacity in floats */
	size_t input_pos;          /* byte offset consumed in current FAudioBuffer */
	size_t input_size;         /* block align per packet */
	uint32_t channels;
	int eos;
	int logged_first_decode;
};

/* Lean sliding-window parameters: FAudio only needs EXTRA_DECODE_PADDING (2 samples)
 * lookback between the main decode and padding decode calls. Compacting at 2048 samples
 * (1 WMAv2 frame) keeps RAM tiny (~16-32 KiB per active voice) while cutting memmove() 4x. */
#define WMADEC_INIT_CAP_SAMPLES    4096u
#define WMADEC_COMPACT_TRIGGER     2048u
#define WMADEC_LOOKBACK_SAMPLES    16u
#define WMADEC_MAX_PKT_RETAIN      8192u

static int wmadec_ensure_cap(FAudioVoice *voice, struct FAudioWMADEC *impl, size_t need_floats)
{
	if (need_floats <= impl->output_cap_floats)
		return 0;
	size_t min_cap = (size_t)WMADEC_INIT_CAP_SAMPLES * (size_t)(impl->channels ? impl->channels : 1u);
	size_t new_cap = impl->output_cap_floats ? (impl->output_cap_floats * 2u) : min_cap;
	while (new_cap < need_floats)
		new_cap *= 2u;
	float *nbuf = (float *)voice->audio->pRealloc(impl->output_buf, new_cap * sizeof(float));
	if (!nbuf)
		return -1;
	impl->output_buf = nbuf;
	impl->output_cap_floats = new_cap;
	return 0;
}

/* Jump directly to the packet containing target_sample (minus 1 packet for MDCT overlap-add
 * priming) using XAudio2's pDecodedPacketCumulativeBytes table instead of re-decoding from byte 0. */
static void wmadec_seek_to_sample(FAudioVoice *voice, struct FAudioWMADEC *impl,
                                  const struct queued_buffer *buffer, size_t target_sample)
{
	avcodec_flush_buffers(impl->ctx);
	impl->base_sample = 0u;
	impl->output_floats = 0u;
	impl->input_pos = 0u;
	impl->eos = 0;

	if (target_sample == 0u || impl->input_size == 0u)
		return;

	const uint32_t *cum = buffer->bufferWMA.pDecodedPacketCumulativeBytes;
	uint32_t pkt_cnt = buffer->bufferWMA.PacketCount;
	if (!cum || pkt_cnt == 0u)
		return;

	uint32_t bps = voice->src.format->wBitsPerSample ? (voice->src.format->wBitsPerSample / 8u) : 2u;
	uint32_t bytes_per_sample = impl->channels * bps;
	if (bytes_per_sample == 0u)
		return;

	/* Binary search for first packet whose cumulative decoded sample count > target_sample */
	uint32_t lo = 0u, hi = pkt_cnt;
	while (lo < hi)
	{
		uint32_t mid = lo + ((hi - lo) >> 1);
		size_t pkt_end_sample = (size_t)(cum[mid] / bytes_per_sample);
		if (pkt_end_sample <= target_sample)
			lo = mid + 1u;
		else
			hi = mid;
	}
	if (lo >= pkt_cnt)
		return;

	/* Step back 1 packet so WMAv2 MDCT overlap-add warms up cleanly without loop click */
	uint32_t start_pkt = (lo > 0u) ? (lo - 1u) : 0u;
	size_t byte_off = (size_t)start_pkt * impl->input_size;
	size_t start_sample = (start_pkt > 0u) ? (size_t)(cum[start_pkt - 1u] / bytes_per_sample) : 0u;
	if (byte_off < buffer->buffer.AudioBytes && start_sample <= target_sample)
	{
		impl->input_pos = byte_off;
		impl->base_sample = start_sample;
	}
}

static int wmadec_drain_frames(FAudioVoice *voice, struct FAudioWMADEC *impl)
{
	int got_any = 0;
	while (1)
	{
		int rc = avcodec_receive_frame(impl->ctx, impl->frame);
		if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF)
			break;
		if (rc < 0)
			return -1;

		uint32_t nsamples = (uint32_t)impl->frame->nb_samples;
		uint32_t ch = impl->channels;
		if (nsamples == 0u || ch == 0u)
		{
			av_frame_unref(impl->frame);
			continue;
		}
		size_t add_floats = (size_t)nsamples * (size_t)ch;
		if (wmadec_ensure_cap(voice, impl, impl->output_floats + add_floats) != 0)
		{
			av_frame_unref(impl->frame);
			return -1;
		}

		float *dst = impl->output_buf + impl->output_floats;
		if (impl->frame->format == AV_SAMPLE_FMT_FLTP)
		{
			if (ch == 1u)
			{
				const float *p0 = (const float *)impl->frame->extended_data[0];
				if (p0) FAudio_memcpy(dst, p0, (size_t)nsamples * sizeof(float));
				else    FAudio_zero(dst, (size_t)nsamples * sizeof(float));
			}
			else if (ch == 2u)
			{
				const float *p0 = (const float *)impl->frame->extended_data[0];
				const float *p1 = (const float *)impl->frame->extended_data[1];
				uint32_t s = 0u;
				if (p0 && p1)
				{
#if defined(WMADEC_NEON)
					for (; s + 4u <= nsamples; s += 4u)
					{
						float32x4x2_t st;
						st.val[0] = vld1q_f32(p0 + s);
						st.val[1] = vld1q_f32(p1 + s);
						vst2q_f32(dst + (size_t)s * 2u, st);
					}
#endif
					for (; s < nsamples; ++s)
					{
						dst[(size_t)s * 2u + 0u] = p0[s];
						dst[(size_t)s * 2u + 1u] = p1[s];
					}
				}
				else
				{
					for (; s < nsamples; ++s)
					{
						dst[(size_t)s * 2u + 0u] = p0 ? p0[s] : 0.0f;
						dst[(size_t)s * 2u + 1u] = p1 ? p1[s] : 0.0f;
					}
				}
			}
			else
			{
				for (uint32_t s = 0; s < nsamples; s++)
				{
					for (uint32_t c = 0; c < ch; c++)
					{
						const float *plane = (const float *)impl->frame->extended_data[c];
						dst[s * ch + c] = plane ? plane[s] : 0.0f;
					}
				}
			}
		}
		else if (impl->frame->format == AV_SAMPLE_FMT_FLT)
		{
			FAudio_memcpy(dst, impl->frame->data[0], add_floats * sizeof(float));
		}
		else if (impl->frame->format == AV_SAMPLE_FMT_S16P)
		{
			for (uint32_t s = 0; s < nsamples; s++)
			{
				for (uint32_t c = 0; c < ch; c++)
				{
					const int16_t *plane = (const int16_t *)impl->frame->extended_data[c];
					dst[s * ch + c] = plane ? ((float)plane[s] * (1.0f / 32768.0f)) : 0.0f;
				}
			}
		}
		else if (impl->frame->format == AV_SAMPLE_FMT_S16)
		{
			const int16_t *src = (const int16_t *)impl->frame->data[0];
			for (size_t i = 0; i < add_floats; i++)
				dst[i] = (float)src[i] * (1.0f / 32768.0f);
		}
		else
		{
			FAudio_zero(dst, add_floats * sizeof(float));
		}

		impl->output_floats += add_floats;
		got_any = 1;
		av_frame_unref(impl->frame);
	}
	return got_any;
}

void decode_wma(FAudioVoice *voice, struct queued_buffer *buffer, float *dst, uint32_t samples)
{
	struct FAudioWMADEC *impl = voice->src.wmadec;
	uint32_t ch = voice->src.format->nChannels;
	size_t total_out_floats = (size_t)samples * (size_t)ch;

	if (!impl || !impl->ctx || ch == 0u)
	{
		FAudio_zero(dst, total_out_floats * sizeof(float));
		return;
	}

	size_t cur_sample = (size_t)voice->src.curBufferOffset;
	/* Loop wrap or initial PlayBegin > 0: jump straight to target WMA packet via cumulative table */
	if (cur_sample < impl->base_sample ||
	    (impl->input_pos == 0u && impl->output_floats == 0u && cur_sample > 0u))
	{
		wmadec_seek_to_sample(voice, impl, buffer, cur_sample);
	}
	/* Lean sliding-window compaction: keep only WMADEC_LOOKBACK_SAMPLES (16 >= EXTRA_DECODE_PADDING=2)
	 * behind cur_sample so output_buf stays tiny (~8-32 KiB) and memmove stays minimal. */
	if (cur_sample > impl->base_sample + WMADEC_COMPACT_TRIGGER)
	{
		size_t drop_samples = cur_sample - impl->base_sample - WMADEC_LOOKBACK_SAMPLES;
		size_t drop_floats = drop_samples * (size_t)ch;
		if (drop_floats > impl->output_floats)
			drop_floats = impl->output_floats;
		if (drop_floats > 0u)
		{
			size_t remain = impl->output_floats - drop_floats;
			if (remain > 0u)
				FAudio_memmove(impl->output_buf, impl->output_buf + drop_floats, remain * sizeof(float));
			impl->output_floats = remain;
			impl->base_sample += (drop_floats / (size_t)ch);
		}
	}

	size_t rel_sample = cur_sample - impl->base_sample;
	size_t pos_floats = rel_sample * (size_t)ch;
	size_t need_floats = pos_floats + total_out_floats;

	while (impl->output_floats < need_floats)
	{
		int drained = wmadec_drain_frames(voice, impl);
		if (drained < 0)
			break;
		if (impl->output_floats >= need_floats)
			break;

		if (impl->input_pos < buffer->buffer.AudioBytes)
		{
			size_t rem = buffer->buffer.AudioBytes - impl->input_pos;
			size_t chunk = (impl->input_size > 0u && impl->input_size < rem) ? impl->input_size : rem;
			if (chunk == 0u)
				break;
			/* Silently ignore all-zero padding packets (avoids FFmpeg nb_frames==0 decode work) */
			const uint8_t *src_pkt = buffer->buffer.pAudioData + impl->input_pos;
			int all_zero = 1;
			size_t z = 0u;
			while (z + 8u <= chunk)
			{
				uint64_t w;
				memcpy(&w, src_pkt + z, 8u);
				if (w != 0u) { all_zero = 0; break; }
				z += 8u;
			}
			if (all_zero)
			{
				for (; z < chunk; ++z)
				{
					if (src_pkt[z] != 0u) { all_zero = 0; break; }
				}
			}
			if (all_zero)
			{
				impl->input_pos += chunk;
				continue;
			}
			if (chunk > impl->pkt_cap)
			{
				uint8_t *nb = (uint8_t *)av_malloc(chunk + AV_INPUT_BUFFER_PADDING_SIZE);
				if (!nb)
					break;
				if (impl->pkt_buf)
					av_free(impl->pkt_buf);
				impl->pkt_buf = nb;
				impl->pkt_cap = chunk;
			}
			FAudio_memcpy(impl->pkt_buf, src_pkt, chunk);
			FAudio_zero(impl->pkt_buf + chunk, AV_INPUT_BUFFER_PADDING_SIZE);
			av_packet_unref(impl->pkt);
			impl->pkt->data = impl->pkt_buf;
			impl->pkt->size = (int)chunk;
			int sret = avcodec_send_packet(impl->ctx, impl->pkt);
			impl->pkt->data = NULL;
			impl->pkt->size = 0;
			if (sret == AVERROR(EAGAIN))
			{
				if (wmadec_drain_frames(voice, impl) <= 0)
					break;
				continue;
			}
			impl->input_pos += chunk;
			if (sret < 0)
			{
				/* Tolerate empty/corrupt/trailing packet silently without log spam */
				continue;
			}
		}
		else if (!impl->eos)
		{
			impl->eos = 1;
			avcodec_send_packet(impl->ctx, NULL);
			wmadec_drain_frames(voice, impl);
			break;
		}
		else
		{
			break;
		}
	}

	size_t copied = 0u;
	if (impl->output_floats > pos_floats)
	{
		size_t avail = impl->output_floats - pos_floats;
		copied = (avail < total_out_floats) ? avail : total_out_floats;
		FAudio_memcpy(dst, impl->output_buf + pos_floats, copied * sizeof(float));
	}
	if (copied < total_out_floats)
		FAudio_zero(dst + copied, (total_out_floats - copied) * sizeof(float));

	if (!impl->logged_first_decode && copied > 0u)
	{
		impl->logged_first_decode = 1;
	}
}

uint32_t FAudio_WMADEC_init(FAudioSourceVoice *voice, uint32_t type)
{
	/* SKYRECOM: Silence FFmpeg stderr spam ("Could not update timestamps for skipped samples"
	 * / "nb_frames is 0") so the real-time AAudio callback thread NEVER blocks on disk I/O! */
	av_log_set_level(AV_LOG_QUIET);

	static const uint8_t wma2_extradata[6] = { 0, 0, 0, 0, 0x1F, 0 };
	uint8_t wma3_extradata[18] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xE0, 0, 0, 0 };
	const FAudioWaveFormatExtensible *wfx = (const FAudioWaveFormatExtensible *)voice->src.format;
	enum AVCodecID codec_id = AV_CODEC_ID_NONE;
	const uint8_t *extra_src = NULL;
	int extra_len = 0;

	if (type == FAUDIO_FORMAT_WMAUDIO2)
	{
		codec_id = AV_CODEC_ID_WMAV2;
		extra_src = wma2_extradata;
		extra_len = (int)sizeof(wma2_extradata);
	}
	else if (type == FAUDIO_FORMAT_WMAUDIO3)
	{
		codec_id = AV_CODEC_ID_WMAPRO;
		wma3_extradata[0] = (uint8_t)(wfx->Format.wBitsPerSample & 0xFFu);
		wma3_extradata[1] = (uint8_t)((wfx->Format.wBitsPerSample >> 8) & 0xFFu);
		for (uint16_t i = 0; i < wfx->Format.nChannels && i < 8; i++)
			wma3_extradata[2] = (uint8_t)((wma3_extradata[2] << 1) | 1u);
		extra_src = wma3_extradata;
		extra_len = (int)sizeof(wma3_extradata);
	}
	else
	{
		return FAUDIO_E_UNSUPPORTED_FORMAT;
	}

	const AVCodec *codec = avcodec_find_decoder(codec_id);
	if (!codec)
		return FAUDIO_E_UNSUPPORTED_FORMAT;

	struct FAudioWMADEC *impl = (struct FAudioWMADEC *)voice->audio->pMalloc(sizeof(*impl));
	if (!impl)
		return FAUDIO_E_OUT_OF_MEMORY;
	FAudio_zero(impl, sizeof(*impl));

	impl->ctx = avcodec_alloc_context3(codec);
	impl->pkt = av_packet_alloc();
	impl->frame = av_frame_alloc();
	if (!impl->ctx || !impl->pkt || !impl->frame)
	{
		if (impl->frame) av_frame_free(&impl->frame);
		if (impl->pkt) av_packet_free(&impl->pkt);
		if (impl->ctx) avcodec_free_context(&impl->ctx);
		voice->audio->pFree(impl);
		return FAUDIO_E_OUT_OF_MEMORY;
	}

	impl->channels = wfx->Format.nChannels;
	impl->input_size = wfx->Format.nBlockAlign;
	impl->ctx->sample_rate = (int)wfx->Format.nSamplesPerSec;
	impl->ctx->bit_rate = (int64_t)wfx->Format.nAvgBytesPerSec * 8;
	impl->ctx->block_align = (int)wfx->Format.nBlockAlign;
	impl->ctx->bits_per_coded_sample = (int)wfx->Format.wBitsPerSample;
	av_channel_layout_default(&impl->ctx->ch_layout, (int)wfx->Format.nChannels);

	if (extra_src && extra_len > 0)
	{
		impl->ctx->extradata = (uint8_t *)av_mallocz((size_t)extra_len + AV_INPUT_BUFFER_PADDING_SIZE);
		if (!impl->ctx->extradata)
		{
			av_frame_free(&impl->frame);
			av_packet_free(&impl->pkt);
			avcodec_free_context(&impl->ctx);
			voice->audio->pFree(impl);
			return FAUDIO_E_OUT_OF_MEMORY;
		}
		FAudio_memcpy(impl->ctx->extradata, extra_src, (size_t)extra_len);
		impl->ctx->extradata_size = extra_len;
	}

	if (avcodec_open2(impl->ctx, codec, NULL) < 0)
	{
		av_frame_free(&impl->frame);
		av_packet_free(&impl->pkt);
		avcodec_free_context(&impl->ctx);
		voice->audio->pFree(impl);
		return FAUDIO_E_UNSUPPORTED_FORMAT;
	}

	if (impl->input_size > 0u)
	{
		impl->pkt_buf = (uint8_t *)av_malloc(impl->input_size + AV_INPUT_BUFFER_PADDING_SIZE);
		if (impl->pkt_buf)
			impl->pkt_cap = impl->input_size;
	}

	voice->src.wmadec = impl;
	return 0;
}

void FAudio_WMADEC_free(FAudioSourceVoice *voice)
{
	struct FAudioWMADEC *impl = voice->src.wmadec;
	if (!impl)
		return;
	FAudio_PlatformLockMutex(voice->audio->sourceLock);
	if (impl->frame) av_frame_free(&impl->frame);
	if (impl->pkt) av_packet_free(&impl->pkt);
	if (impl->pkt_buf) av_free(impl->pkt_buf);
	if (impl->ctx) avcodec_free_context(&impl->ctx);
	if (impl->output_buf) voice->audio->pFree(impl->output_buf);
	voice->audio->pFree(impl);
	voice->src.wmadec = NULL;
	voice->src.decode = NULL;
	FAudio_PlatformUnlockMutex(voice->audio->sourceLock);
}

void FAudio_WMADEC_end_buffer(FAudioSourceVoice *voice)
{
	struct FAudioWMADEC *impl = voice->src.wmadec;
	if (!impl)
		return;
	if (impl->ctx)
		avcodec_flush_buffers(impl->ctx);
	/* Keep modest output_buf (<= 8192*ch floats) across buffers to avoid RT heap churn; trim large spikes */
	const size_t retain_limit = 8192u * (size_t)(impl->channels > 0u ? impl->channels : 2u);
	if (impl->output_buf && impl->output_cap_floats > retain_limit)
	{
		voice->audio->pFree(impl->output_buf);
		impl->output_buf = NULL;
		impl->output_cap_floats = 0u;
	}
	if (impl->pkt_buf && impl->pkt_cap > WMADEC_MAX_PKT_RETAIN)
	{
		av_free(impl->pkt_buf);
		impl->pkt_buf = NULL;
		impl->pkt_cap = 0u;
	}
	impl->base_sample = 0u;
	impl->output_floats = 0u;
	impl->input_pos = 0u;
	impl->eos = 0;
	impl->logged_first_decode = 0;
}

#endif /* HAVE_WMADEC */
