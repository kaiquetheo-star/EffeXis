#include <media/StillImage.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>


namespace media
{

std::vector<uint8_t> scaleRgba(const uint8_t* rgba, int width, int height, int outWidth)
{
    outWidth = std::clamp(outWidth, 16, std::max(16, width));
    const int outHeight = std::max(2, (int)std::lround((double)height * outWidth / std::max(1, width)));

    std::vector<uint8_t> scaled((size_t)outWidth * outHeight * 4, 0);

    SwsContext* sws = sws_getContext(width, height, AV_PIX_FMT_RGBA, outWidth, outHeight, AV_PIX_FMT_RGBA, SWS_AREA, nullptr, nullptr, nullptr);

    if (!sws) {
        return scaled;
    }

    const uint8_t* source[4] = { rgba, nullptr, nullptr, nullptr };
    const int sourceLines[4] = { width * 4, 0, 0, 0 };
    uint8_t* destination[4] = { scaled.data(), nullptr, nullptr, nullptr };
    const int destinationLines[4] = { outWidth * 4, 0, 0, 0 };

    sws_scale(sws, source, sourceLines, 0, height, destination, destinationLines);
    sws_freeContext(sws);

    return scaled;
}


std::vector<uint8_t> encodePng(const uint8_t* rgba, int width, int height, int outWidth)
{
    if (outWidth <= 0 || outWidth > width) {
        outWidth = width;
    }

    outWidth = std::clamp(outWidth, 2, std::max(2, width));
    const int outHeight = std::max(2, (int)std::lround((double)height * outWidth / std::max(1, width)));
    std::vector<uint8_t> png;

    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    AVCodecContext* context = codec ? avcodec_alloc_context3(codec) : nullptr;

    if (!context) {
        return png;
    }

    context->width = outWidth;
    context->height = outHeight;
    context->pix_fmt = AV_PIX_FMT_RGB24;
    context->time_base = { 1, 25 };

    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    SwsContext* sws = sws_getContext(width, height, AV_PIX_FMT_RGBA, outWidth, outHeight, AV_PIX_FMT_RGB24, SWS_AREA, nullptr, nullptr, nullptr);

    frame->format = AV_PIX_FMT_RGB24;
    frame->width = outWidth;
    frame->height = outHeight;

    if (sws && avcodec_open2(context, codec, nullptr) >= 0 && av_frame_get_buffer(frame, 0) >= 0) {
        const uint8_t* source[4] = { rgba, nullptr, nullptr, nullptr };
        const int sourceLines[4] = { width * 4, 0, 0, 0 };
        sws_scale(sws, source, sourceLines, 0, height, frame->data, frame->linesize);

        if (avcodec_send_frame(context, frame) >= 0 && avcodec_send_frame(context, nullptr) >= 0) {
            while (avcodec_receive_packet(context, packet) >= 0) {
                png.insert(png.end(), packet->data, packet->data + packet->size);
                av_packet_unref(packet);
            }
        }
    }

    sws_freeContext(sws);
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&context);

    return png;
}


std::vector<uint8_t> readImage(const std::filesystem::path& path, int& width, int& height)
{
    width = 0;
    height = 0;

    std::vector<uint8_t> rgba;

    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_PNG);
    AVCodecContext* context = codec ? avcodec_alloc_context3(codec) : nullptr;

    if (!context) {
        return rgba;
    }

    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();

    if (avcodec_open2(context, codec, nullptr) >= 0) {
        std::vector<uint8_t> file;
        {
            std::ifstream stream(path, std::ios::binary);

            if (stream) {
                stream.seekg(0, std::ios::end);
                file.resize((size_t)std::max<std::streamoff>(0, stream.tellg()));
                stream.seekg(0, std::ios::beg);

                if (!file.empty()) {
                    stream.read((char*)file.data(), (std::streamsize)file.size());
                }
            }
        }

        if (!file.empty() && av_new_packet(packet, (int)file.size()) >= 0) {
            std::memcpy(packet->data, file.data(), file.size());

            if (avcodec_send_packet(context, packet) >= 0 && avcodec_receive_frame(context, frame) >= 0 &&
                frame->width > 0 && frame->height > 0) {
                SwsContext* sws = sws_getContext(frame->width, frame->height, (AVPixelFormat)frame->format,
                    frame->width, frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);

                if (sws) {
                    width = frame->width;
                    height = frame->height;
                    rgba.resize((size_t)width * height * 4);

                    uint8_t* destination[4] = { rgba.data(), nullptr, nullptr, nullptr };
                    const int destinationLines[4] = { width * 4, 0, 0, 0 };
                    sws_scale(sws, frame->data, frame->linesize, 0, height, destination, destinationLines);
                    sws_freeContext(sws);
                }
            }
        }
    }

    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&context);

    return rgba;
}

} // namespace media
