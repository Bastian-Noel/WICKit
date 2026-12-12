// Test-only tool (never installed): develops a RAW file with LibRaw directly, from a file path
// (LibRaw's own file datastream), with the same settings as the img_raw backend, and compares
// the result with a PNG written by wickitprobe (decoded with the Windows PNG decoder).
// The e2e test uses it as the pixel reference: Python is too slow for 24-megapixel images.
//
// Usage: raw_reference <file.raw> [<wickitprobe output.png>]
// Prints one JSON line: camera, orientation, embedded thumbnails, developed size and, with a
// PNG, {"compare": {"width", "height", "max_diff", "differing"}} (differing = samples whose
// difference is above 1). Exit 2 when LibRaw cannot develop the file.

#include <windows.h>
#include <wincodec.h>

#include <libraw.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <print>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <wil/com.h>
#include <wil/resource.h>

#include "develop_params.h"

namespace
{

std::wstring widen(const char* s)
{
    const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    std::wstring out(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1)
    {
        MultiByteToWideChar(CP_ACP, 0, s, -1, out.data(), n);
    }
    return out;
}

// Decodes a PNG to 64bppRGBA with WIC. Empty on failure.
std::vector<uint16_t> readPng(const char* path, UINT& w, UINT& h)
{
    std::vector<uint16_t> pixels;
    wil::com_ptr_nothrow<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
    {
        return pixels;
    }
    wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
    wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
    wil::com_ptr_nothrow<IWICFormatConverter> converter;
    if (FAILED(factory->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat64bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
    {
        return pixels;
    }
    pixels.resize(static_cast<size_t>(w) * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 8, static_cast<UINT>(pixels.size() * 2),
                                     reinterpret_cast<BYTE*>(pixels.data()))))
    {
        pixels.clear();
    }
    return pixels;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2 && argc != 3)
    {
        std::println(stderr, "usage: raw_reference <file.raw> [<image.png>]");
        return 1;
    }
    auto coinit = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
    auto lr = std::make_unique<LibRaw>(LIBRAW_OPTIONS_NO_DATAERR_CALLBACK);
    wickit::raw::applyDevelopParams(*lr);

    nlohmann::json info;
    int rc = lr->open_file(argv[1]);
    if (rc != LIBRAW_SUCCESS)
    {
        std::println(stderr, "open_file: {}", libraw_strerror(rc));
        return 2;
    }
    const libraw_data_t& d = lr->imgdata;
    info["make"] = d.idata.make;
    info["model"] = d.idata.model;
    info["maker_index"] = d.idata.maker_index;
    info["dng"] = d.idata.dng_version != 0;
    info["flip"] = d.sizes.flip;
    nlohmann::json thumbs = nlohmann::json::array();
    for (int i = 0; i < d.thumbs_list.thumbcount && i < LIBRAW_THUMBNAIL_MAXCOUNT; ++i)
    {
        const auto& t = d.thumbs_list.thumblist[i];
        thumbs.push_back({{"format", static_cast<int>(t.tformat)},
                          {"width", t.twidth},
                          {"height", t.theight},
                          {"length", t.tlength}});
    }
    info["thumbs"] = thumbs;

    if ((rc = lr->unpack()) != LIBRAW_SUCCESS || (rc = lr->dcraw_process()) != LIBRAW_SUCCESS)
    {
        std::println(stderr, "unpack/dcraw_process: {}", libraw_strerror(rc));
        return 2;
    }
    info["errors"] = lr->error_count();
    int err = 0;
    std::unique_ptr<libraw_processed_image_t, decltype(&LibRaw::dcraw_clear_mem)> image(
        lr->dcraw_make_mem_image(&err), &LibRaw::dcraw_clear_mem);
    if (!image || err != LIBRAW_SUCCESS || image->bits != 16 || (image->colors != 3 && image->colors != 1))
    {
        std::println(stderr, "dcraw_make_mem_image: {}", libraw_strerror(err));
        return 2;
    }
    info["width"] = image->width;
    info["height"] = image->height;
    info["colors"] = image->colors;

    if (argc == 3)
    {
        UINT w = 0;
        UINT h = 0;
        const std::vector<uint16_t> png = readPng(argv[2], w, h);
        nlohmann::json cmp{{"width", w}, {"height", h}, {"max_diff", -1}, {"differing", -1}};
        if (!png.empty() && w == image->width && h == image->height)
        {
            int maxDiff = 0;
            uint64_t differing = 0;
            const int colors = image->colors;
            for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i)
            {
                const auto* s = reinterpret_cast<const uint16_t*>(image->data) + i * colors;
                const uint16_t* p = png.data() + i * 4;
                const int rgb[3] = {s[0], colors == 3 ? s[1] : s[0], colors == 3 ? s[2] : s[0]};
                const int got[3] = {p[0], p[1], p[2]};
                for (int c = 0; c < 3; ++c)
                {
                    const int diff = std::abs(rgb[c] - got[c]);
                    maxDiff = std::max(maxDiff, diff);
                    differing += diff > 1 ? 1 : 0;
                }
                maxDiff = std::max(maxDiff, 65535 - static_cast<int>(p[3]));
            }
            cmp["max_diff"] = maxDiff;
            cmp["differing"] = differing;
        }
        info["compare"] = cmp;
    }
    std::println("{}", info.dump());
    return 0;
}
