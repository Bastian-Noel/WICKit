// Test helper: writes a solid-color JPEG or TIFF with the WIC encoders of Windows (previews embedded
// in the AI / EPS samples of test_vector_ps.py: XMP thumbnail JPEG, DOS EPS TIFF preview).
//
//   make_vector_previews <jpeg|tiff> <output> <width> <height> <RRGGBB>

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include <wil/com.h>
#include <wil/result.h>

int wmain(int argc, wchar_t** argv)
try
{
    if (argc != 6)
    {
        std::fputs("usage: make_vector_previews <jpeg|tiff> <output> <width> <height> <RRGGBB>\n", stderr);
        return 1;
    }
    const bool jpeg = std::wstring(argv[1]) == L"jpeg";
    const UINT w = static_cast<UINT>(_wtoi(argv[3]));
    const UINT h = static_cast<UINT>(_wtoi(argv[4]));
    const unsigned long rgb = std::wcstoul(argv[5], nullptr, 16);
    if (w == 0 || h == 0 || w > 4096 || h > 4096)
    {
        return 1;
    }
    auto co = wil::CoInitializeEx(COINIT_MULTITHREADED);
    auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    std::vector<BYTE> pixels(size_t{w} * h * 3);
    for (size_t i = 0; i < pixels.size(); i += 3)
    {
        pixels[i + 0] = static_cast<BYTE>(rgb & 0xFF);         // B
        pixels[i + 1] = static_cast<BYTE>((rgb >> 8) & 0xFF);  // G
        pixels[i + 2] = static_cast<BYTE>((rgb >> 16) & 0xFF); // R
    }
    wil::com_ptr<IStream> stream;
    THROW_IF_FAILED(SHCreateStreamOnFileEx(argv[2], STGM_WRITE | STGM_CREATE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream));
    wil::com_ptr<IWICBitmapEncoder> encoder;
    THROW_IF_FAILED(factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatTiff, nullptr, &encoder));
    THROW_IF_FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    wil::com_ptr<IWICBitmapFrameEncode> frame;
    wil::com_ptr<IPropertyBag2> options;
    THROW_IF_FAILED(encoder->CreateNewFrame(&frame, &options));
    if (jpeg)
    {
        PROPBAG2 name{};
        name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT quality{};
        quality.vt = VT_R4;
        quality.fltVal = 1.0f;
        THROW_IF_FAILED(options->Write(1, &name, &quality));
    }
    THROW_IF_FAILED(frame->Initialize(options.get()));
    THROW_IF_FAILED(frame->SetSize(w, h));
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    THROW_IF_FAILED(frame->SetPixelFormat(&format));
    THROW_IF_FAILED(frame->WritePixels(h, w * 3, static_cast<UINT>(pixels.size()), pixels.data()));
    THROW_IF_FAILED(frame->Commit());
    THROW_IF_FAILED(encoder->Commit());
    return 0;
}
catch (...)
{
    std::fputs("make_vector_previews: failed\n", stderr);
    return 2;
}
