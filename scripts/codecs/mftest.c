/* SPDX-License-Identifier: GPL-3.0-or-later */
/* mftest.exe - the minimal Media Foundation test of docs/research/VIDEO_CODECS.md
 * ("Test minimalny"): the Source Reader path Unity's VideoPlayer takes on Windows.
 *   mftest.exe [file] [rgb32|nv12] [noaudio]
 * file defaults to test.mp4 beside the exe. Each step's HRESULT, the native and
 * chosen media types (FourCC, size, rate), frame and sample counts, the first
 * frame's checksum (FNV-1a 32) and the decode time go to stdout and to
 * mftest.txt beside the exe: codes and numbers only (no paths, no names).
 * Exit status: 0 all steps S_OK and at least one frame, 1 otherwise.
 * Build: x86_64-w64-mingw32-gcc -O2 -municode mftest.c -lmfplat -lmfreadwrite -lmfuuid -lole32 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>

#define MAX_FRAMES 100000u          /* explicit limit: a 2 s clip has 60 frames */
#define MAX_SAMPLES 1000000u        /* reads of either stream */
static FILE *report;
static int failed;

static void out(const char *fmt, ...)
{ va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); if (report) { va_start(a, fmt); vfprintf(report, fmt, a); va_end(a); fflush(report); } fflush(stdout); }
static HRESULT step(const char *name, HRESULT hr) { out("%-28s 0x%08lx%s\n", name, (unsigned long)hr, SUCCEEDED(hr) ? "" : " FAIL"); if (FAILED(hr)) failed = 1; return hr; }
static void fourcc(const GUID *g, char s[5]) { DWORD v = g->Data1; for (int i = 0; i < 4; i++) { char c = (char)((v >> (8 * i)) & 0xff); s[i] = c >= 32 && c < 127 ? c : '.'; } s[4] = 0; }

/* MFGetAttributeSize/Ratio are C++ inlines in mfapi.h: the packed UINT64 by hand. */
static void pair(IMFMediaType *type, REFGUID key, UINT32 *hi, UINT32 *lo) { UINT64 v = 0; IMFMediaType_GetUINT64(type, key, &v); *hi = (UINT32)(v >> 32); *lo = (UINT32)v; }

static void describe(const char *what, IMFMediaType *type)
{
    GUID major = {0}, sub = {0}; char cc[5]; UINT32 w = 0, h = 0, num = 0, den = 0, ch = 0, rate = 0, bits = 0;
    IMFMediaType_GetGUID(type, &MF_MT_MAJOR_TYPE, &major); IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &sub); fourcc(&sub, cc);
    if (IsEqualGUID(&major, &MFMediaType_Video)) {
        pair(type, &MF_MT_FRAME_SIZE, &w, &h); pair(type, &MF_MT_FRAME_RATE, &num, &den);
        out("%-28s video %s 0x%08lx %ux%u %u/%u\n", what, cc, (unsigned long)sub.Data1, w, h, num, den);
    } else if (IsEqualGUID(&major, &MFMediaType_Audio)) {
        IMFMediaType_GetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, &ch); IMFMediaType_GetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        IMFMediaType_GetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        out("%-28s audio 0x%08lx ch %u rate %u bits %u\n", what, (unsigned long)sub.Data1, ch, rate, bits);
    } else out("%-28s other 0x%08lx\n", what, (unsigned long)major.Data1);
}

static HRESULT want(IMFSourceReader *reader, DWORD stream, const GUID *major, const GUID *sub, const char *name)
{
    IMFMediaType *type = NULL; HRESULT hr = MFCreateMediaType(&type);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, major);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, sub);
    if (SUCCEEDED(hr)) hr = IMFSourceReader_SetCurrentMediaType(reader, stream, NULL, type);
    step(name, hr);
    if (type) IMFMediaType_Release(type);
    if (SUCCEEDED(hr) && SUCCEEDED(IMFSourceReader_GetCurrentMediaType(reader, stream, &type))) { describe("  current", type); IMFMediaType_Release(type); }
    return hr;
}

int wmain(int argc, wchar_t **argv)
{
    wchar_t dir[MAX_PATH], file[MAX_PATH], path[MAX_PATH]; const wchar_t *mode = L"rgb32"; int audio = 1;
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH); wchar_t *slash;
    if (!n || n >= MAX_PATH) return 1;
    if ((slash = wcsrchr(dir, L'\\'))) slash[1] = 0;
    if (_snwprintf(path, MAX_PATH, L"%lsmftest.txt", dir) < 0) return 1;
    report = _wfopen(path, L"w");
    if (argc > 1) wcsncpy(file, argv[1], MAX_PATH - 1), file[MAX_PATH - 1] = 0;
    else if (_snwprintf(file, MAX_PATH, L"%lstest.mp4", dir) < 0) return 1;
    for (int i = 2; i < argc; i++) { if (!wcscmp(argv[i], L"nv12")) mode = L"nv12"; else if (!wcscmp(argv[i], L"noaudio")) audio = 0; }
    out("mftest 1 mode %ls audio %d\n", mode, audio);

    IMFAttributes *attrs = NULL; IMFSourceReader *reader = NULL; LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    if (FAILED(step("CoInitializeEx", CoInitializeEx(NULL, COINIT_MULTITHREADED)))) goto done;
    if (FAILED(step("MFStartup", MFStartup(MF_VERSION, MFSTARTUP_FULL)))) goto done;
    if (FAILED(step("MFCreateAttributes", MFCreateAttributes(&attrs, 2)))) goto done;
    step("ENABLE_VIDEO_PROCESSING", IMFAttributes_SetUINT32(attrs, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE));
    QueryPerformanceCounter(&t0);
    if (FAILED(step("MFCreateSourceReaderFromURL", MFCreateSourceReaderFromURL(file, attrs, &reader)))) goto done;

    DWORD video = (DWORD)-1, sound = (DWORD)-1;
    for (DWORD s = 0; s < 16; s++) {
        IMFMediaType *native = NULL; GUID major; char label[32];
        if (FAILED(IMFSourceReader_GetNativeMediaType(reader, s, 0, &native))) break;
        snprintf(label, sizeof(label), "native stream %lu", (unsigned long)s); describe(label, native);
        if (SUCCEEDED(IMFMediaType_GetGUID(native, &MF_MT_MAJOR_TYPE, &major))) {
            if (IsEqualGUID(&major, &MFMediaType_Video) && video == (DWORD)-1) video = s;
            if (IsEqualGUID(&major, &MFMediaType_Audio) && sound == (DWORD)-1) sound = s;
        }
        IMFMediaType_Release(native);
    }
    out("%-28s video %ld audio %ld\n", "streams", (long)(int)video, (long)(int)sound);
    step("SetStreamSelection(all,0)", IMFSourceReader_SetStreamSelection(reader, MF_SOURCE_READER_ALL_STREAMS, FALSE));
    if (video != (DWORD)-1) {
        step("SetStreamSelection(video)", IMFSourceReader_SetStreamSelection(reader, video, TRUE));
        want(reader, video, &MFMediaType_Video, wcscmp(mode, L"nv12") ? &MFVideoFormat_RGB32 : &MFVideoFormat_NV12,
             wcscmp(mode, L"nv12") ? "SetCurrentMediaType(RGB32)" : "SetCurrentMediaType(NV12)");
    } else { out("no video stream FAIL\n"); failed = 1; }
    if (audio && sound != (DWORD)-1) {
        step("SetStreamSelection(audio)", IMFSourceReader_SetStreamSelection(reader, sound, TRUE));
        want(reader, sound, &MFMediaType_Audio, &MFAudioFormat_Float, "SetCurrentMediaType(Float)");
    }
    if (failed) goto done;

    unsigned frames = 0, reads = 0, eos = 0, first_bytes = 0; unsigned long long audio_bytes = 0; UINT32 crc = 2166136261u, channels = 0;
    if (audio && sound != (DWORD)-1) { IMFMediaType *t; if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(reader, sound, &t))) { IMFMediaType_GetUINT32(t, &MF_MT_AUDIO_NUM_CHANNELS, &channels); IMFMediaType_Release(t); } }
    unsigned want_eos = (video != (DWORD)-1) + (audio && sound != (DWORD)-1);
    HRESULT hr = S_OK;
    while (eos < want_eos && reads < MAX_SAMPLES && frames < MAX_FRAMES) {
        DWORD index = 0, flags = 0; LONGLONG ts = 0; IMFSample *sample = NULL;
        hr = IMFSourceReader_ReadSample(reader, MF_SOURCE_READER_ANY_STREAM, 0, &index, &flags, &ts, &sample); reads++;
        if (FAILED(hr)) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) eos++;
        if (flags & MF_SOURCE_READERF_ERROR) { hr = E_FAIL; if (sample) IMFSample_Release(sample); break; }
        if (!sample) continue;
        IMFMediaBuffer *buffer = NULL; BYTE *data; DWORD len = 0;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &buffer)) && SUCCEEDED(IMFMediaBuffer_Lock(buffer, &data, NULL, &len))) {
            if (index == video) { if (!frames++) { first_bytes = len; for (DWORD i = 0; i < len; i++) crc = (crc ^ data[i]) * 16777619u; } }
            else if (index == sound) audio_bytes += len;
            IMFMediaBuffer_Unlock(buffer);
        }
        if (buffer) IMFMediaBuffer_Release(buffer);
        IMFSample_Release(sample);
    }
    QueryPerformanceCounter(&t1);
    step("ReadSample loop", hr);
    out("%-28s %u (first %u bytes, fnv1a 0x%08x)\n", "video frames", frames, first_bytes, crc);
    out("%-28s %llu (channels %u)\n", "audio samples per channel", channels ? audio_bytes / (4ull * channels) : 0ull, channels);
    out("%-28s %u reads, %u end of stream\n", "reads", reads, eos);
    out("%-28s %.1f ms\n", "decode time", (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart);
    if (!frames) failed = 1;
done:
    if (reader) IMFSourceReader_Release(reader);
    if (attrs) IMFAttributes_Release(attrs);
    MFShutdown(); CoUninitialize();
    out("result %s\n", failed ? "FAIL" : "OK");
    if (report) fclose(report);
    return failed;
}
