// Render output: Blender's Output properties (image_settings, ffmpeg, filepath) and the writers of every image
// format Blender saves, all our own code (no libraries): PNG 8/16, JPEG, BMP, Targa (RLE and raw), TIFF 8/16
// (none/Deflate/LZW/PackBits), OpenEXR and OpenEXR multilayer (half/float; none/RLE/ZIPS/ZIP/PIZ), Radiance HDR,
// Iris, Cineon, DPX, JPEG 2000 (JP2/J2K, reversible 5/3 wavelet) and WebP (lossless). Video in videoout.h.
// "As rendered": 8-16-bit formats take the display transform of the scene's view (colormgmt.h); EXR, HDR, DPX and
// Cineon keep the scene-linear values (DPX and Cineon clamped to 0..1), like Blender 5.x.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TL_OUTPUT_PATH_LEN 260

// RenderSettings.out.file_format (order = the .tlend's)
typedef enum ImageFormat {
    IMF_PNG = 0,
    IMF_JPEG,
    IMF_BMP,
    IMF_TARGA,
    IMF_TARGA_RAW,
    IMF_TIFF,
    IMF_OPEN_EXR,
    IMF_OPEN_EXR_MULTILAYER,
    IMF_HDR,
    IMF_IRIS,
    IMF_CINEON,
    IMF_DPX,
    IMF_JPEG2000,
    IMF_WEBP,
    IMF_FFMPEG, // video (videoout.h)
    IMF_COUNT
} ImageFormat;

typedef enum ImageColorMode { IMC_BW = 0, IMC_RGB = 1, IMC_RGBA = 2 } ImageColorMode;
// OpenEXR codecs (the ones written; Blender's others fall back to ZIP)
typedef enum ExrCodec { EXR_NONE = 0, EXR_RLE, EXR_ZIPS, EXR_ZIP, EXR_PIZ, EXR_CODEC_COUNT } ExrCodec;
typedef enum TiffCodec { TIFF_NONE = 0, TIFF_DEFLATE, TIFF_LZW, TIFF_PACKBITS, TIFF_CODEC_COUNT } TiffCodec;
typedef enum Jpeg2kCodec { JP2_JP2 = 0, JP2_J2K = 1 } Jpeg2kCodec;

// Video containers and codecs (Blender's ffmpeg.format / ffmpeg.codec identifiers in videoout.c)
typedef enum VideoContainer {
    VID_MPEG4 = 0, VID_MKV, VID_WEBM, VID_AVI, VID_QUICKTIME, VID_OGG, VID_CONTAINER_COUNT
} VideoContainer;
typedef enum VideoCodec {
    VCODEC_H264 = 0, VCODEC_H265, VCODEC_AV1, VCODEC_VP9, VCODEC_MPEG4, VCODEC_PNG, VCODEC_FFV1, VCODEC_PRORES,
    VCODEC_DNXHD, VCODEC_HUFFYUV, VCODEC_QTRLE, VCODEC_THEORA, VCODEC_MJPEG, VCODEC_RAW, VCODEC_COUNT
} VideoCodec;
// Blender's constant_rate_factor: NONE = constant bitrate (video_bitrate)
typedef enum VideoQuality {
    VQ_NONE = 0, VQ_LOSSLESS, VQ_PERC_LOSSLESS, VQ_HIGH, VQ_MEDIUM, VQ_LOW, VQ_VERYLOW, VQ_LOWEST, VQ_COUNT
} VideoQuality;
typedef enum VideoSpeed { VSPEED_BEST = 0, VSPEED_GOOD, VSPEED_REALTIME } VideoSpeed;

typedef struct OutputSettings {
    char filepath[TL_OUTPUT_PATH_LEN]; // Blender's render.filepath ("//render/": relative to the .tlend; # = frame)
    bool use_file_extension;  // add the format's extension
    bool use_overwrite;       // render frames whose file exists
    int file_format;          // ImageFormat
    int color_mode;           // ImageColorMode
    int color_depth;          // bits per channel: 8, 10, 12, 16 or 32 (what the format allows)
    int compression;          // PNG: 0..100 %
    int quality;              // JPEG, JPEG 2000, WebP: 0..100 (WebP 100 = lossless)
    int exr_codec;            // ExrCodec
    int tiff_codec;           // TiffCodec
    int jpeg2k_codec;         // Jpeg2kCodec
    bool cineon_log;          // DPX: log encoding (Cineon always)
    int cineon_black, cineon_white; // printing density code values (95, 685)
    float cineon_gamma;       // 1.7
    // video
    int video_container;      // VideoContainer
    int video_codec;          // VideoCodec
    int video_quality;        // VideoQuality
    int video_speed;          // VideoSpeed (encoder preset)
    int video_bitrate;        // kbit/s for VQ_NONE
    int video_gop;            // keyframe interval (frames)
    // the movie's audio track and the mixdown (Blender's ffmpeg.audio_codec, audio_bitrate, audio_channels, audio_mixrate)
    int audio_codec;          // AudioCodec (videoout.h)
    int audio_bitrate;        // kbit/s
    int audio_channels;       // 1 or 2
    int audio_mixrate;        // Hz
} OutputSettings;

void output_settings_default(OutputSettings* o);

// Blender's identifiers and the UI names (msgids)
const char* imf_blender_id(int format);  // "PNG", "OPEN_EXR", "FFMPEG"...
int imf_from_blender_id(const char* id); // -1 unknown
const char* imf_label(int format);
const char* imf_extension(int format, const OutputSettings* o); // ".png", ".exr" ("" for video: videoout.h)
bool imf_is_video(int format);
bool imf_is_float(int format); // EXR, HDR, DPX, Cineon: scene-linear data
// What the format allows (the UI shows only these)
bool imf_has_color_mode(int format, int mode);
bool imf_has_depth(int format, int depth);
int imf_default_depth(int format);
// Fixes color mode and depth for the format (after switching formats)
void output_settings_validate(OutputSettings* o);

// An image to save: scene-linear RGB floats (the render) and the display-referred RGB floats in [0, 1] of the view;
// alpha may be NULL (1). Top row first.
// Multilayer EXR only: one more channel, always written as a 32-bit float (ID passes: Cryptomatte's ranks must not
// be rounded to half), and a string attribute of the header (the metadata readers look for).
#define OUT_EXTRA_MAX 60
typedef struct OutChannel {
    char name[96];     // the full channel name ("ViewLayer.CryptoObject00.r")
    const float* data; // w*h, top row first
    int stride;        // floats between two pixels of this channel in data (0 = 1)
} OutChannel;
typedef struct OutAttr {
    char name[96];
    const char* value;
} OutAttr;

typedef struct OutImage {
    int w, h;
    const float* linear;  // w*h*3
    const float* display; // w*h*3 (colormgmt.h), for the non-float formats
    const float* alpha;   // w*h or NULL
    const char* layer;    // multilayer EXR: the view layer ("ViewLayer")
    const OutChannel* extra; // multilayer EXR: more channels (at most OUT_EXTRA_MAX), NULL: none
    int extra_count;
    const OutAttr* attrs;    // multilayer EXR: string attributes
    int attr_count;
} OutImage;

// Writes the image in the settings' format (atomically: a temporary file then replaced). False with the reason.
bool image_write(const char* path_utf8, const OutImage* im, const OutputSettings* o, char* err, size_t err_cap);
// Encoders into memory (malloc'd), for the AVI writer and the tests: JPEG of 8-bit RGB(A)/grey and PNG.
uint8_t* jpeg_encode(const uint8_t* pix, int w, int h, int comps, int quality, size_t* out_len);
uint8_t* png_encode(const uint8_t* pix, int w, int h, int comps, int depth, int compression, size_t* out_len);

// The output path of a frame as Blender builds it (BKE_image_path_from_imformat): "//" relative to the .tlend's
// folder (or the working folder when unsaved), "#" runs replaced by the zero-padded frame (4 digits when there is
// none and the path is a folder or has no "#"), then the extension. `blend_dir` may be NULL.
void output_frame_path(const OutputSettings* o, const char* blend_dir, int frame, char* out, size_t cap);
// The movie's path (Blender's ffmpeg_filepath_get): the "#" run replaced by "start-end", or "0001-0250" appended,
// then `ext` unless the path already ends with it.
void output_movie_path(const OutputSettings* o, const char* blend_dir, int start, int end, const char* ext, char* out,
                       size_t cap);
// The output path after a folder was picked with "..." (Blender's directory browser): the folder, "//" relative when it is
// inside blend_dir (Blender's Relative Path), then the file prefix the path had after its last separator ("frame_####").
void output_path_with_folder(const char* filepath, const char* folder, const char* blend_dir, char* out, size_t cap);
