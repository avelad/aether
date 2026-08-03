/*
 * The Mac's own camera, in the shape the board's MIPI-CSI camera has.
 *
 * board.h's contract is a pool the driver owns: get() borrows a frame, put()
 * hands it back, and the pixels are RGB565 because that is what the P4's
 * sensor pipeline and the JPEG encoder both speak. AVFoundation will deliver
 * BGRA, so this converts once per frame and keeps a small ring of its own —
 * the same borrow-and-return discipline, so app_camera cannot tell which
 * camera it is looking through.
 *
 * SDL2 has no video capture (SDL3 does), so this is AVFoundation directly, and
 * therefore Apple-only. Everywhere else the stub in board_sim.c stands and the
 * viewfinder stays blank, which is what it did before.
 *
 * IT DEGRADES HONESTLY. No camera, or camera access refused, means start()
 * returns false and app_camera says it has no hardware — the same answer it
 * gave when this file did not exist. macOS asks the user the first time, and a
 * refusal is indistinguishable from having no camera, which is correct: both
 * mean there are no frames.
 */
#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>

#include "board.h"

#include <stdio.h>
#include <string.h>

/* Three is enough for borrow-convert-return without the capture thread ever
 * waiting on the UI: one being filled, one held by the app, one spare. */
#define RING 3

@interface AetherCam : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@end

typedef struct {
    uint8_t *pixels;
    size_t   len;
    uint32_t w, h;
    bool     filled;      /* has a frame nobody has taken yet */
    bool     lent;        /* the app is holding it */
} slot_t;

static AVCaptureSession   *s_session;
static AetherCam          *s_delegate;
static dispatch_queue_t    s_queue;
static slot_t              s_ring[RING];
static NSLock             *s_lock;
static bool                s_running;

/* BGRA -> RGB565, which is the one conversion this file exists to do. */
static void bgra_to_rgb565(const uint8_t *src, size_t src_stride,
                           uint8_t *dst, uint32_t w, uint32_t h)
{
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * src_stride;
        uint16_t *d = (uint16_t *)(dst + (size_t)y * w * 2);
        for (uint32_t x = 0; x < w; x++, s += 4)
            d[x] = (uint16_t)(((s[2] & 0xF8) << 8) | ((s[1] & 0xFC) << 3) | (s[0] >> 3));
    }
}

@implementation AetherCam
- (void)captureOutput:(AVCaptureOutput *)output
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
       fromConnection:(AVCaptureConnection *)connection
{
    (void)output; (void)connection;
    CVImageBufferRef img = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!img) return;
    CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    uint32_t w = (uint32_t)CVPixelBufferGetWidth(img);
    uint32_t h = (uint32_t)CVPixelBufferGetHeight(img);
    size_t stride = CVPixelBufferGetBytesPerRow(img);
    const uint8_t *base = CVPixelBufferGetBaseAddress(img);

    [s_lock lock];
    /* Overwrite the oldest frame that nobody is holding rather than queueing:
     * a viewfinder wants the newest picture, and a backlog is just latency. */
    slot_t *pick = NULL;
    for (int i = 0; i < RING; i++) {
        if (s_ring[i].lent) continue;
        if (!pick || !s_ring[i].filled) pick = &s_ring[i];
    }
    if (pick) {
        static bool announced = false;
        if (!announced) { announced = true; printf("I sim: first camera frame %ux%u\n", w, h); }
        size_t need = (size_t)w * h * 2;
        if (pick->len != need) {
            free(pick->pixels);
            pick->pixels = malloc(need);
            pick->len = pick->pixels ? need : 0;
        }
        if (pick->pixels) {
            bgra_to_rgb565(base, stride, pick->pixels, w, h);
            pick->w = w; pick->h = h; pick->filled = true;
        }
    }
    [s_lock unlock];
    CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
}
@end

bool board_camera_start(void)
{
    if (s_running) return true;
    @autoreleasepool {
        AVCaptureDevice *dev = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
        if (!dev) { printf("I sim: no camera on this machine\n"); return false; }

        /* macOS gates the camera behind TCC, and a session started without
         * permission runs happily and delivers nothing — a black viewfinder
         * with no error, which is the worst possible failure. Ask first, and
         * say which it is. */
        AVAuthorizationStatus st =
            [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
        if (st == AVAuthorizationStatusNotDetermined) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo
                                     completionHandler:^(BOOL granted) {
                (void)granted;
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW,
                                                       10ull * NSEC_PER_SEC));
            st = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
        }
        if (st != AVAuthorizationStatusAuthorized) {
            printf("I sim: camera access not granted (status %ld) — the viewfinder\n"
                   "       stays blank. macOS only grants this to an app bundle\n"
                   "       launched by LaunchServices, the same wall the Bluetooth\n"
                   "       bridge hit; see sim/bridge/build.sh.\n", (long)st);
            return false;
        }

        NSError *err = nil;
        AVCaptureDeviceInput *in = [AVCaptureDeviceInput deviceInputWithDevice:dev error:&err];
        if (!in) {
            /* Almost always "not authorised". Same outcome as no camera: no
             * frames, so the app says it has none. */
            printf("I sim: camera unavailable (%s)\n",
                   err ? err.localizedDescription.UTF8String : "no input");
            return false;
        }

        s_lock    = [[NSLock alloc] init];
        s_session = [[AVCaptureSession alloc] init];
        s_session.sessionPreset = AVCaptureSessionPreset640x480;
        if (![s_session canAddInput:in]) { s_session = nil; return false; }
        [s_session addInput:in];

        AVCaptureVideoDataOutput *out = [[AVCaptureVideoDataOutput alloc] init];
        out.videoSettings = @{ (id)kCVPixelBufferPixelFormatTypeKey:
                                   @(kCVPixelFormatType_32BGRA) };
        out.alwaysDiscardsLateVideoFrames = YES;
        s_queue    = dispatch_queue_create("aether.camera", DISPATCH_QUEUE_SERIAL);
        s_delegate = [[AetherCam alloc] init];
        [out setSampleBufferDelegate:s_delegate queue:s_queue];
        if (![s_session canAddOutput:out]) { s_session = nil; return false; }
        [s_session addOutput:out];

        [s_session startRunning];
        s_running = true;
        printf("I sim: camera is %s\n", dev.localizedName.UTF8String);
    }
    return true;
}

bool board_camera_get(board_frame_t *out)
{
    if (!s_running || !out) return false;
    /* Briefly, as the board's does: the first frame after startRunning takes a
     * moment and returning false immediately would look like a dead camera. */
    for (int wait = 0; wait < 100; wait++) {
        [s_lock lock];
        for (int i = 0; i < RING; i++) {
            if (s_ring[i].filled && !s_ring[i].lent) {
                s_ring[i].lent = true;
                s_ring[i].filled = false;
                out->data = s_ring[i].pixels;
                out->len  = s_ring[i].len;
                out->width = s_ring[i].w;
                out->height = s_ring[i].h;
                out->slot = i;
                [s_lock unlock];
                return true;
            }
        }
        [s_lock unlock];
        usleep(10000);
    }
    return false;
}

void board_camera_put(board_frame_t *frame)
{
    if (!frame || frame->slot < 0 || frame->slot >= RING) return;
    [s_lock lock];
    s_ring[frame->slot].lent = false;
    [s_lock unlock];
    frame->data = NULL;
}

void board_camera_stop(void)
{
    if (!s_running) return;
    [s_session stopRunning];
    s_session = nil;
    s_delegate = nil;
    s_running = false;
    [s_lock lock];
    for (int i = 0; i < RING; i++) {
        free(s_ring[i].pixels);
        memset(&s_ring[i], 0, sizeof s_ring[i]);
    }
    [s_lock unlock];
}

/*
 * JPEG encoding, through ImageIO.
 *
 * The board has a hardware encoder; this Mac has ImageIO, which ships with the
 * OS and costs no new dependency. It matters for more than the camera: with the
 * stub that used to stand here returning false, the shutter always ended in
 * "could not save the photo", and os_screenshot could never write a file
 * either. Two features that looked broken were one missing function.
 *
 * The honest difference from the board is the same one as the decoder: this is
 * software and the P4's is silicon, so it is slower. Nothing about the file it
 * produces differs.
 */
bool board_jpeg_encode_rgb565(const void *px, uint32_t w, uint32_t h,
                              int quality, uint8_t **out, size_t *out_len)
{
    if (!px || !w || !h || !out || !out_len) return false;
    *out = NULL;
    *out_len = 0;

    /* CoreGraphics has no 5-6-5 input, so widen once. The low bits are
     * replicated into the gap rather than zero-filled, so that full-scale in
     * stays full-scale out and white does not come back as 0xf8f8f8. */
    const uint16_t *src = (const uint16_t *)px;
    size_t npx = (size_t)w * h;
    uint8_t *rgb = malloc(npx * 3);
    if (!rgb) return false;
    for (size_t i = 0; i < npx; i++) {
        uint16_t v = src[i];
        uint8_t r = (uint8_t)((v >> 11) & 0x1f);
        uint8_t g = (uint8_t)((v >> 5) & 0x3f);
        uint8_t b = (uint8_t)(v & 0x1f);
        rgb[i * 3 + 0] = (uint8_t)((r << 3) | (r >> 2));
        rgb[i * 3 + 1] = (uint8_t)((g << 2) | (g >> 4));
        rgb[i * 3 + 2] = (uint8_t)((b << 3) | (b >> 2));
    }

    bool ok = false;
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, rgb, npx * 3, NULL);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGImageRef img = NULL;
    if (prov && cs)
        img = CGImageCreate(w, h, 8, 24, (size_t)w * 3, cs,
                            kCGBitmapByteOrderDefault | kCGImageAlphaNone,
                            prov, NULL, false, kCGRenderingIntentDefault);

    CFMutableDataRef dst = img ? CFDataCreateMutable(NULL, 0) : NULL;
    CGImageDestinationRef sink =
        dst ? CGImageDestinationCreateWithData(dst, CFSTR("public.jpeg"), 1, NULL) : NULL;
    if (sink) {
        /* board.h says quality, ImageIO wants 0..1. Clamp: app_camera picks 90,
         * but a caller that passes 0 should get a small file, not a failure. */
        int q = quality < 1 ? 1 : (quality > 100 ? 100 : quality);
        CFNumberRef qn = NULL;
        double qd = q / 100.0;
        qn = CFNumberCreate(NULL, kCFNumberDoubleType, &qd);
        const void *keys[] = {kCGImageDestinationLossyCompressionQuality};
        const void *vals[] = {qn};
        CFDictionaryRef props = CFDictionaryCreate(NULL, keys, vals, 1,
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        CGImageDestinationAddImage(sink, img, props);
        ok = CGImageDestinationFinalize(sink);
        if (props) CFRelease(props);
        if (qn) CFRelease(qn);
    }

    if (ok) {
        CFIndex n = CFDataGetLength(dst);
        /* board.h's contract: a plain malloc the caller hands to free(). Copying
         * out of the CFData is what keeps that true. */
        uint8_t *buf = malloc((size_t)n);
        if (buf) {
            memcpy(buf, CFDataGetBytePtr(dst), (size_t)n);
            *out = buf;
            *out_len = (size_t)n;
        } else {
            ok = false;
        }
    }

    if (sink) CFRelease(sink);
    if (dst) CFRelease(dst);
    if (img) CGImageRelease(img);
    if (cs) CGColorSpaceRelease(cs);
    if (prov) CGDataProviderRelease(prov);
    free(rgb);
    return ok;
}
