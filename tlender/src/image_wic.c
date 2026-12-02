// The Windows Imaging Component (image_read.h): the formats whose codecs come with Windows or its extensions — AVIF and
// HEIF (the HEIF / AV1 extensions of the Microsoft Store), GIF, ICO, JPEG XR — and any other format the system knows.
// The first frame, as 8-bit RGBA (straight alpha).
#include "image_read.h"

#include <string.h>

#include "i18n.h"

#ifdef _WIN32
#define COBJMACROS
#include <windows.h>
#include <wincodec.h>

static const GUID TL_CLSID_WICImagingFactory = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const GUID TL_IID_IWICImagingFactory = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID TL_GUID_WICPixelFormat32bppRGBA = { 0xf5c7ad2d, 0x6a8d, 0x43dd, { 0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9 } };

bool image_decode_wic(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n == 0 || n > 0xffffffffu) {
        imgr_err(err, cap, N_("Formato de imagem não reconhecido."));
        return false;
    }
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED); // a thread that has COM already keeps its model
    bool uninit = SUCCEEDED(co);
    IWICImagingFactory* f = NULL;
    IWICStream* st = NULL;
    IWICBitmapDecoder* dec = NULL;
    IWICBitmapFrameDecode* fr = NULL;
    IWICFormatConverter* cv = NULL;
    bool ok = false;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(&TL_CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &TL_IID_IWICImagingFactory, (void**)&f)))
        goto done;
    if (FAILED(IWICImagingFactory_CreateStream(f, &st)) || FAILED(IWICStream_InitializeFromMemory(st, (BYTE*)d, (DWORD)n)))
        goto done;
    if (FAILED(IWICImagingFactory_CreateDecoderFromStream(f, (IStream*)st, NULL, WICDecodeMetadataCacheOnDemand, &dec)))
        goto done;
    if (FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) || FAILED(IWICBitmapFrameDecode_GetSize(fr, &w, &h))) goto done;
    if (FAILED(IWICImagingFactory_CreateFormatConverter(f, &cv)) ||
        FAILED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource*)fr, &TL_GUID_WICPixelFormat32bppRGBA,
                                              WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)))
        goto done;
    if (!imgr_alloc8(out, (int)w, (int)h, err, cap)) goto done;
    if (FAILED(IWICFormatConverter_CopyPixels(cv, NULL, w * 4, w * h * 4, out->rgba8))) {
        image_decoded_free(out);
        goto done;
    }
    ok = true;
done:
    if (cv) IWICFormatConverter_Release(cv);
    if (fr) IWICBitmapFrameDecode_Release(fr);
    if (dec) IWICBitmapDecoder_Release(dec);
    if (st) IWICStream_Release(st);
    if (f) IWICImagingFactory_Release(f);
    if (uninit) CoUninitialize();
    if (!ok && err && cap && !err[0])
        imgr_err(err, cap, N_("Formato de imagem não reconhecido (para AVIF e HEIF, instale as extensões HEIF e AV1 do Windows)."));
    return ok;
}
#else
bool image_decode_wic(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    (void)d, (void)n, (void)out;
    imgr_err(err, cap, N_("Formato de imagem não reconhecido."));
    return false;
}
#endif
