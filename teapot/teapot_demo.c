/**
 * Copyright (c) 2026 Raspberry Pi Ltd.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "teapot_demo.h"

#define MAXT 2352 // Maximum number of visible triangles in the animation

/* Global state */

static int teapot_width_in_bytes = 752;
static int teapot_frame_height = 240;
static int teapot_pal = 0;
static int teapot_nt = 0;
static int32_t teapot_triangs[MAXT][4]; // Display (Y<<16)|X in units of pixel/8; last entry is colour
static uint16_t teapot_palette[256][4];

static int32_t R[3][3] = { // Rotation matrix, initial values (Q12)
  { 4096, 0, 0 },
  { 0, 4096, 0 },
  { 0, 0, 4096 },
};

/*
 * Convert (R,G,B) to an array of four unsigned shorts.
 * The index should be the scanline number modulo 4 (modulo 2 for NTSC).
 * Each byte-pair yields for four samples, assuming 2-byte alignment.
 */

#define CLIP(v) (((v)<3)?3:((v)>15)?15:(v))

static void mk_colour(uint8_t r, uint8_t g, uint8_t b, uint16_t pattern[4])
{
    if (teapot_pal) {
      // PAL: See BT.470-6. Coefficients for 10 * [Y-U Y+V Y+U Y-V ]' are:
      //
      // [ 10 -10   0 ] [ 1    0    0  ] [  .299  .587  .114 ] [ R / 255 ]
      // [ 10   0  10 ] [ 0  .493   0  ] [ -.299 -.587  .886 ] [ G / 255 ]
      // [ 10  10   0 ] [ 0    0  .877 ] [  .701 -.587 -.114 ] [ B / 255 ]
      // [ 10   0 -10 ]
      //
      // which equals:  [  4.4641   8.7639  -3.2540 ] [ R / 255 ]
      //                [  9.1378   0.7220   0.1142 ] [ G / 255 ]
      //                [  1.5159   2.9761   5.4820 ] [ B / 255 ]
      //                [ -3.1578  11.0180   2.1138 ]
      //
      pattern[0] = CLIP((0x440 + 9 * g + 4 * r - 3 * b) >> 8) +
              16 * CLIP((0x4c0 + 9 * r + g) >> 8) +
             256 * CLIP((0x440 + r + 3 * g + 6 * b) >> 8) +
            4096 * CLIP((0x4c0 + 11 * g - 3 * r + 2 * b) >> 8);
      pattern[1] = ((pattern[0] & 0xf0f0) >> 4) | ((pattern[0] & 0x0f0f) << 4);
      pattern[2] = (pattern[0] >> 8) | (pattern[0] << 8);
      pattern[3] = (pattern[1] >> 8) | (pattern[1] << 8);
    }
    else {
      // NTSC is specified in terms of I and Q, but the underlying B-Y and R-Y
      // (U, V) are the same as above (if we ignore chroma bandwidth limiting).
      // Our sample locations are such that U and V are square waves, so we'll
      // scale them by about 1.1/sqrt(2) for comparable power to a sine wave.
      // The NTSC colour space is not sRGB, but never mind.
      //
      // [ 9 -9 -9 ] [ 1   0   0 ] [ 1    0    0  ] [  .299  .587  .114 ] [ R / 255 ]
      // [ 9 -9  9 ] [ 0  .75  0 ] [ 0  .493   0  ] [ -.299 -.587  .886 ] [ G / 255 ]
      // [ 9  9  9 ] [ 0   0 .75 ] [ 0    0  .877 ] [  .701 -.587 -.114 ] [ B / 255 ]
      // [ 9  9 -9 ]
      //
      // which equals: [ -0.4637  10.7113  -1.2709 ] [ R / 255 ]
      //               [  7.8357   3.7615  -2.6206 ] [ G / 255 ]
      //               [  5.8457  -0.1453   3.2761 ] [ B / 255 ]
      //               [ -2.4537   6.8045   4.6258 ]
      pattern[0] = CLIP((0x520 + 10 * g - b) >> 8) +
              16 * CLIP((0x5a0 + 8 * r + 4 * g - 3 * b) >> 8) +
             256 * CLIP((0x520 + 6 * r + 3 * b) >> 8) +
            4096 * CLIP((0x5a0 + 7 * g + 4 * b - 2 * r) >> 8);
      pattern[1] = (pattern[0] >> 8) | (pattern[0] << 8);
      pattern[2] = pattern[0];
      pattern[3] = pattern[1];
    }
}

#undef CLIP

static void mk_palette()
{
  // 6x6x6 colour cube
  for(int i = 0; i < 216; i++) {
    mk_colour(51 * (i%6), 51 * ((i/6)%6), 51 * ((i/36)%6), teapot_palette[i]);
  }
  // 40 grey levels
  for(int i = 216; i < 256; i++) {
    mk_colour((1674*(i-216)) >> 8, (1674*(i-216)) >> 8, (1674*(i-216)) >> 8, teapot_palette[i]);
  }
}

#define SORT3(a,b,c) do { \
    int32_t tmp;                                     \
    if ((a) > (b)) tmp = (a), (a) = (b), (b) = tmp;  \
    if ((b) > (c)) tmp = (b), (b) = (c), (c) = tmp;  \
    if ((a) > (b)) tmp = (a), (a) = (b), (b) = tmp;  \
  } while (0)                                        \

#include "teapot_data.h"

static int zcmp(const void *a, const void *b)
{
  return ((uint32_t *)a)[3] - ((uint32_t *)b)[3];
}

static void make_teapot()
{
  static uint32_t vv[1176], zz[1176];
  int ntriang = 0;

  for(int i = 0; i < sizeof(teapot_vertices)/sizeof(teapot_vertices[0]); i++) {
    int x, y, z;
    x = (R[0][0]*teapot_vertices[i][0] + R[1][0]*teapot_vertices[i][1] + R[2][0]*teapot_vertices[i][2] + 2048) >> 12;
    y = (R[0][1]*teapot_vertices[i][0] + R[1][1]*teapot_vertices[i][1] + R[2][1]*teapot_vertices[i][2] + 2048) >> 12;
    z = (R[0][2]*teapot_vertices[i][0] + R[1][2]*teapot_vertices[i][1] + R[2][2]*teapot_vertices[i][2] + 2048) >> 12;
    z = (teapot_frame_height << 19) / ((7<<14) + z);
    x = (x * z) >> 15;
    y = (y * z) >> 15;
    x = x + (x >> 2) + (teapot_width_in_bytes << 3);
    if (x < 0) x = 0;
    if (x > 16*teapot_width_in_bytes) x = 16*teapot_width_in_bytes;
    vv[i] = (teapot_frame_height << 18) + x - (y << 16);
    zz[i] = z >> 2;
  }
  for(int i = 0; i < sizeof(teapot_polygons)/sizeof(teapot_polygons[0]); i++) {
    int32_t t0, t1, t2, z;
    t0 = vv[teapot_polygons[i][0]];
    t1 = vv[teapot_polygons[i][1]];
    t2 = vv[teapot_polygons[i][2]];
    z = zz[teapot_polygons[i][0]] + zz[teapot_polygons[i][1]] + zz[teapot_polygons[i][2]];
    if (((t0 & 0xffff) - (t1 & 0xffff)) * ((t0 >> 16) - (t2 >> 16)) >
	((t0 >> 16) - (t1 >> 16)) * ((t0 & 0xffff) - (t2 & 0xffff))) {
        // face is oriented towards the camera
      SORT3(t0, t1, t2);
      teapot_triangs[ntriang][0] = t0;
      teapot_triangs[ntriang][1] = t1;
      teapot_triangs[ntriang][2] = t2;
      teapot_triangs[ntriang++][3] = (teapot_polygons[i][3] & 255) | (z << 8);
    }
  }

  // Sort by triangles by their sum-of-vertex inverse-Z; i.e. from back to front.
  qsort(teapot_triangs, ntriang, sizeof(teapot_triangs[0]), zcmp);
  
  teapot_nt = ntriang;
}

static void draw_triangle(uint8_t *buffer, int32_t v0, int32_t v1, int32_t v2,
                          uint16_t pattern[4], int stripe_height, int chroma_phase, int stride_in_bytes)
{
  int32_t slope02 = (v2 >> 16) - (v0 >> 16);
  int32_t slope01 = (v1 >> 16) - (v0 >> 16);
  int32_t slope12 = (v2 >> 16) - (v1 >> 16);
  slope02 = (slope02) ? ((v2 - v0) << 18) / slope02 : 0;
  slope01 = (slope01) ? ((v1 - v0) << 18) / slope01 : 0;
  slope12 = (slope12) ? ((v2 - v1) << 18) / slope12 : 0;
  // iterate over all the integer Y positions that are inside the triangle
  int i = (v0 >= 0) ? (v0 >> 20) + 1 : 0;
  int x0 = (v0 << 18) + slope02 * (int32_t)(16*i - (v0 >> 16));
  int x1 = (v0 << 18) + slope01 * (int32_t)(16*i - (v0 >> 16));
  slope02 <<= 4;
  slope01 <<= 4;
  for(; i <= (v1 >> 20); ++i) {
    if (i >= stripe_height) return;
    hfill_nybble_pattern(buffer + i * stride_in_bytes, pattern[(i + chroma_phase)&3], x0 >> 21, x1 >> 21);
    x0 += slope02;
    x1 += slope01;
  }
  x1 = (v1 << 18) + slope12 * (int32_t)(16*i - (v1 >> 16));
  slope12 <<= 4;
  for(; i <= (v2 >> 20) && i < stripe_height; ++i) {
    hfill_nybble_pattern(buffer + i * stride_in_bytes, pattern[(i + chroma_phase)&3], x0 >> 21, x1 >> 21);
    x0 += slope02;
    x1 += slope12;
  }
}

void teapot_demo_init(int width_in_nybbles, int full_frame_height, int pal)
{
  teapot_width_in_bytes = width_in_nybbles >> 1;
  teapot_frame_height = full_frame_height;
  teapot_pal = pal;

  memset(R, 0, sizeof(R));
  R[0][0] = 4096;
  R[1][1] = 4096;
  R[2][2] = 4096;

  mk_palette();
  make_teapot();
}

void teapot_demo_render(void *buffer, int start_y, int stripe_height, int chroma_phase)
{
  uint8_t *p8 = (uint8_t *)buffer;
  int w1 = teapot_width_in_bytes / 3;
  int i;
  for(i = 0; i < stripe_height && i < 4; ++i) {
    for(int j = 1; j < 7; ++j) {
      uint32_t c = teapot_palette[((j&2) ? 0 : 5) + ((j&4) ? 0 : 30) + ((j&1) ? 0 : 180)][(chroma_phase + i ) & 3];
      hfill_nybble_pattern(p8 + i * teapot_width_in_bytes, c, (j-1)*w1, j*w1);
    }
  }
  for(; i < stripe_height; ++i) {
    memcpy(p8 + i * teapot_width_in_bytes, p8 + (i - 4) * teapot_width_in_bytes, teapot_width_in_bytes);
  }

  for(int t = 0; t < teapot_nt; t++) {
    int32_t v0 = teapot_triangs[t][0] - (start_y << 19);
    int32_t v1 = teapot_triangs[t][1] - (start_y << 19);
    int32_t v2 = teapot_triangs[t][2] - (start_y << 19);
    if (v2 > 0 && v0 < (stripe_height << 20)) {
      draw_triangle(p8, v0, v1, v2, teapot_palette[teapot_triangs[t][3] & 255], stripe_height, chroma_phase, teapot_width_in_bytes);
    }
  }
}

void teapot_demo_update()
{
  static const int COSA_Q14 = 16381;
  static const int SINA_Q14 = 321;
  static const int COSB_Q14 = 16383;
  static const int SINB_Q14 = 181;
  static const int COSC_Q14 = 16384;
  static const int SINC_Q14 = 16;
  static int s0 = 0, c0 = 16384;
  static int s1 = 0, c1 = 16384;
  static int s2 = 0, c2 = 16384;
  int i, j, t;

  // Rotate the 2-vectors and renormalize them
  t  = (COSA_Q14*c0 + SINA_Q14*s0 + 8192) >> 14;
  s0 = (COSA_Q14*s0 - SINA_Q14*c0 + 8192) >> 14;
  c0 = t;
  t = ((3 << 28) - c0*c0 - s0*s0 + 8192) >> 14;
  c0 = (t * c0 + 32768) >> 15;
  s0 = (t * s0 + 32768) >> 15;
  t  = (COSB_Q14*c1 + SINB_Q14*s1 + 8192) >> 14;
  s1 = (COSB_Q14*s1 - SINB_Q14*c1 + 8192) >> 14;
  c1 = t;
  t = ((3 << 28) - c1*c1 - s1*s1 + 8192) >> 14;
  c1 = (t * c1 + 32768) >> 15;
  s1 = (t * s1 + 32768) >> 15;
  t  = (COSC_Q14*c2 + SINC_Q14*s2 + 8192) >> 14;
  s2 = (COSC_Q14*s2 - SINC_Q14*c2 + 8192) >> 14;
  c2 = t;
  t = ((3 << 28) - c2*c2 - s2*s2 + 8192) >> 14;
  c2 = (t * c2 + 32768) >> 15;
  s2 = (t * s2 + 32768) >> 15;

  // Build the 3x3 rotation matrix
  int32_t R1[3][3] = {
    { c0,  0, s0 },
    { 0,16384, 0 },
    { -s0, 0, c0 }
  };
  int32_t R2[3][3] = {
    { 16384, 0, 0 },
    { 0,  c1,  s1 },
    { 0, -s1,  c1 }
  };
  int32_t R3[3][3] = {
    { c2,  0, s2 },
    { 0,16384, 0 },
    { -s2, 0, c2 }
  };
  int32_t Rtmp[3][3];
  for(i = 0; i < 3; i++) {
    for(j = 0; j < 3; j++) {
      Rtmp[i][j] = (R1[i][0]*R2[0][j] + R1[i][1]*R2[1][j] + R1[i][2]*R2[2][j] + 32768) >> 16;
    }
  }
  for(i = 0; i < 3; i++) {
    for(j = 0; j < 3; j++) {
      R[i][j] = (Rtmp[i][0]*R3[0][j] + Rtmp[i][1]*R3[1][j] + Rtmp[i][2]*R3[2][j] + 8192) >> 14;
    }
  }

  make_teapot();
}
