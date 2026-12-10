/*
 * Declarations of the libbpg 0.9.8 encoder API defined in bpgenc.c (which has no header for
 * them), copied from bpgenc.c by the OmniCodec overlay port. bpgenc.c: Copyright (c) 2014
 * Fabrice Bellard, MIT licence (see share/libbpg/copyright). Built with the JCTVC encoder only.
 */
#ifndef BPGENC_API_H
#define BPGENC_API_H

#include <stdint.h>
#include <stdio.h> /* bpgenc.h uses FILE */
#include "bpgenc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BPGMetaData {
    uint32_t tag;
    uint8_t *buf; /* malloc()ed, freed by the encoder */
    int buf_len;
    struct BPGMetaData *next;
} BPGMetaData;

typedef enum {
    HEVC_ENCODER_JCTVC,
    HEVC_ENCODER_COUNT,
} HEVCEncoderEnum;

typedef struct BPGEncoderContext BPGEncoderContext;

typedef struct BPGEncoderParameters {
    int qp; /* 0 ... 51 */
    int alpha_qp; /* -1 ... 51. -1 means same as qp */
    int lossless; /* true if lossless compression (qp and alpha_qp are ignored) */
    BPGImageFormatEnum preferred_chroma_format;
    int sei_decoded_picture_hash; /* 0, 1 */
    int compress_level; /* 1 ... 9 */
    int verbose;
    HEVCEncoderEnum encoder_type;
    int animated; /* 0 ... 1: if true, encode as animated image */
    uint16_t loop_count; /* animations: number of loops. 0=infinite */
    uint16_t frame_delay_num;
    uint16_t frame_delay_den;
} BPGEncoderParameters;

typedef int BPGEncoderWriteFunc(void *opaque, const uint8_t *buf, int buf_len);

Image *image_alloc(int w, int h, BPGImageFormatEnum format, int has_alpha,
                   BPGColorSpaceEnum color_space, int bit_depth);
void image_free(Image *img);
Image *load_image(BPGMetaData **pmd, const char *infilename,
                  BPGColorSpaceEnum color_space, int bit_depth,
                  int limited_range, int premultiplied_alpha);
BPGMetaData *bpg_md_alloc(uint32_t tag);
void bpg_md_free(BPGMetaData *md);

BPGEncoderParameters *bpg_encoder_param_alloc(void);
void bpg_encoder_param_free(BPGEncoderParameters *p);
BPGEncoderContext *bpg_encoder_open(BPGEncoderParameters *p);
void bpg_encoder_set_extension_data(BPGEncoderContext *s, BPGMetaData *md);
int bpg_encoder_set_frame_duration(BPGEncoderContext *s, int frame_ticks);
/* 'img' is modified. Animations: img = NULL ends the stream. */
int bpg_encoder_encode(BPGEncoderContext *s, Image *img, BPGEncoderWriteFunc *write_func, void *opaque);
void bpg_encoder_close(BPGEncoderContext *s);

#ifdef __cplusplus
}
#endif

#endif
