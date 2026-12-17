// Private: FFmpeg includes and shared helpers for mats_media. Never include from public headers.
#pragma once
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/version.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/motion_vector.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
#include <libavutil/version.h>
#include <libavutil/video_enc_params.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "mats/core/Frame.h"
#include "mats/core/FrameSource.h"
#include "mats/core/Status.h"
#include "mats/media/Demuxer.h"
#include "mats/media/Scaler.h"

// Feature guards for FFmpeg 5.1 .. 7.x
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(59, 63, 100)
#define MATS_FF_HAVE_COPY_OPAQUE 1
#else
#define MATS_FF_HAVE_COPY_OPAQUE 0
#endif
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(58, 7, 100)
#define MATS_FF_HAVE_FRAME_FLAGS 1  // AV_FRAME_FLAG_KEY / INTERLACED / TOP_FIELD_FIRST
#else
#define MATS_FF_HAVE_FRAME_FLAGS 0
#endif

namespace mats {
namespace media {

// Access to the demuxer's libavformat context for the decoders (defined in Demuxer.cpp).
struct DemuxerAccess {
  static AVFormatContext* context(const Demuxer& d);
  static AVStream* stream(const Demuxer& d, int index);
};

namespace ff {

std::string errorString(int err);
// Pixel format mapping. fullRange is set when the AV format implies full range (yuvj*).
PixelFormat fromAvPixFmt(int avFmt, bool* fullRange = nullptr);
int toAvPixFmt(PixelFormat f);  // AV_PIX_FMT_NONE when not representable
int bitDepthOf(int avFmt);
std::string chromaFormatOf(int avFmt);  // "4:2:0", "4:2:2", "4:4:4", "4:0:0", "RGB"
int swsFlags(ScaleAlgo algo);
int swsColorspaceFor(int isoMatrix, int height);  // SWS_CS_*

// Points an AVFrame (no buffer ownership) at the planes of a VideoFrame. Returns false if unsupported.
bool wrapVideoFrame(const VideoFrame& f, AVFrame* av);
// Copies an AVFrame into a VideoFrame (plane data + colour/picture fields). Unsupported pixel formats are
// converted via swscale (*swsCache may be nullptr initially) when convertUnsupported is set.
Status avFrameToVideoFrame(const AVFrame* src, VideoFrame* dst, SwsContext** swsCache, bool convertUnsupported);
// Converts a VideoFrame into a freshly allocated AVFrame of the given format/size via swscale.
Status convertToAvFrame(const VideoFrame& in, int avFmt, int outW, int outH, int flags, SwsContext** swsCache, AVFrame** out);

AVDictionary* makeDict(const std::vector<std::pair<std::string, std::string>>& options);
void describeStream(AVFormatContext* fmt, AVStream* st, StreamDescriptor* out, bool openDecoder);
void describeFormat(AVFormatContext* fmt, const std::string& url, MediaDescriptor* out, bool openDecoders);
// Default block grid size per codec for the GUI overlay.
int defaultBlockGrid(int codecId);
// Looks up a decoder by codec name ("h264", "av1") or decoder name ("libdav1d").
const AVCodec* findDecoderByName(const std::string& name);

}  // namespace ff
}  // namespace media
}  // namespace mats
