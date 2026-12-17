// Fills a VqStreamInfoTree with the "Stream" panel content: stream type, chroma, bit depth, resolution, frame rate,
// duration, frame counts per type with share bars, sizes / encode ratio, bit allocation, instant bitrate, QP,
// optional ePSNR estimate and the syntax element "distribution (bits)" when a block parser produced one.
#pragma once
#include <QString>
#include <cstdint>

#include "mats/core/Frame.h"
#include "modules/vq_estimator/model/VqEsProbe.h"
#include "modules/vq_estimator/model/VqInput.h"

namespace mats::gui {
class VqStreamInfoTree;
}

namespace mats::gui::vq {

QString groupDigits(qint64 v);  // "3 127 776"
void fillEncodedInfo(VqStreamInfoTree* tree, const EsProbeResult& r, bool showEPsnr);
// Raw / decoded input without bitstream analysis.
void fillPlainInfo(VqStreamInfoTree* tree, const InputSpec& spec, int width, int height, mats::PixelFormat format, double fps, int64_t frames,
                   const QString& codec = QString());

}  // namespace mats::gui::vq
