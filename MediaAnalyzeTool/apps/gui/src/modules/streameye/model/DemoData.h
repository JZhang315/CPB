// Synthetic StreamEye data used by --selftest and when no file is open: an HEVC Main 3840x2160 30 fps stream of 300
// pictures with a hierarchical B GOP (mini-GOP of 4, B-pyramid), 64x64 CTUs with a CU quadtree, PUs with merge / AMVP
// motion, TUs, QP, SAO, syntax trees, DPB snapshots, a CPB simulation and painted pictures. Every value is generated
// deterministically; the model is flagged as demo (StreamEyeModel::isDemo()).
#pragma once

namespace mats::gui::se {

class StreamEyeModel;

namespace DemoData {
void populate(StreamEyeModel* model);
}

}  // namespace mats::gui::se
