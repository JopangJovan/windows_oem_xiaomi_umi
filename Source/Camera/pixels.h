/* pixels.c: the vector parts of isp.h */
void pixels_unpack(const unsigned char *line, unsigned short *to, unsigned width);
void pixels_bin(const unsigned short *top, const unsigned short *bottom, short *r, short *g, short *b, unsigned width,
                unsigned red, int black_level);
void pixels_shade_matrix(short *const in[3], unsigned short *const linear[3], unsigned width,
                         const int *const shade[3], const int k[3], const int m[9]);
void pixels_yuv(unsigned char *const rgb[3], unsigned char *line, unsigned char *uv, unsigned width, unsigned saturation);
void pixels_smooth(const unsigned char *up, const unsigned char *line, const unsigned char *down, unsigned char *to,
                   unsigned width, unsigned step, unsigned reach, int threshold);
void pixels_sharpen(const unsigned char *up, const unsigned char *line, const unsigned char *down, unsigned char *to,
                    unsigned width);
void pixels_blend(unsigned char *line, unsigned char *old, unsigned char *uv, unsigned char *old_uv, unsigned width,
                  int have_previous, int limit_value, int new_share, int motion_limit);
