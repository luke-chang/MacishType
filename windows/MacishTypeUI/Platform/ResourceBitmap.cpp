#include "ResourceBitmap.h"

#include <wincodec.h>

#pragma comment(lib, "windowscodecs")

namespace MacishType::Windows {

using Microsoft::WRL::ComPtr;

ComPtr<ID2D1Bitmap> LoadIconResource(ID2D1DeviceContext *context, int id,
                                     int size) {
    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                                               MAKEINTRESOURCEW(id), IMAGE_ICON,
                                               size, size, 0));
    if (icon == nullptr) {
        return nullptr;
    }
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> source;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<ID2D1Bitmap> bitmap;
    bool made =
        SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                   CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateBitmapFromHICON(icon, &source)) &&
        SUCCEEDED(wic->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(source.Get(),
                                        GUID_WICPixelFormat32bppPBGRA,
                                        WICBitmapDitherTypeNone, nullptr, 0,
                                        WICBitmapPaletteTypeMedianCut)) &&
        SUCCEEDED(context->CreateBitmapFromWicBitmap(converter.Get(), nullptr,
                                                     &bitmap));
    DestroyIcon(icon);
    return made ? bitmap : nullptr;
}

} // namespace MacishType::Windows
