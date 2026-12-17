// Container / stream description gathered from libavformat (like a "media info" report).
#pragma once

#include <string>
#include <vector>

struct AVFormatContext;

namespace cpb {

struct MediaField {
    std::string key;
    std::string value;
};

struct MediaSection {
    std::string kind;   // "General", "Program", "Video", "Audio", "Subtitle", "Data", "Attachment"
    std::string title;  // e.g. "Video #0 - H.264 / AVC"
    int streamIndex = -1;
    bool analysed = false; // the video stream used for the CPB analysis
    std::vector<MediaField> fields;
    std::vector<MediaField> tags; // container metadata
};

struct MediaInfo {
    int revision = 0;   // incremented each time the input is (re)opened
    bool valid = false;
    std::vector<MediaSection> sections;
    std::string text() const; // plain-text report
};

// Fills a MediaInfo from an opened AVFormatContext (after avformat_find_stream_info).
// fileSize < 0: unknown (network / custom I/O).
MediaInfo buildMediaInfo(const AVFormatContext* fmt, int analysedStream, const std::string& source, long long fileSize,
                         bool live);

} // namespace cpb
