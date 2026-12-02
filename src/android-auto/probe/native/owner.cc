#include "events.h"

namespace {

/* Itanium ARM32 C++ ABI, matching the pinned IVideoSinkCallbacks declaration.
 * Ownership is transferred through the application's native shared pointer. */
class VideoCallback {
public:
    VideoCallback(void *context, secondary_notify notify) : context_(context), notify_(notify) {}
    virtual ~VideoCallback() { notify_(context_, SECONDARY_VIDEO_DESTROY, 0, 0, nullptr, 0); }
    virtual void skipped(int, uint64_t) {}
    virtual void data(int session, uint64_t stamp, const void *, const uint8_t *bytes, unsigned size)
    {
        notify_(context_, SECONDARY_FRAME, session, stamp, bytes, size);
    }
    virtual void codec(const uint8_t *bytes, unsigned size)
    {
        notify_(context_, SECONDARY_CONFIG, 0, 0, bytes, size);
    }
    virtual void setup(int codec) { emit(SECONDARY_SETUP, codec); }
    virtual void start(int session) { emit(SECONDARY_BEGIN, session); }
    virtual void stop(int session) { emit(SECONDARY_STOP, session); }
    virtual void configuration(int index) { emit(SECONDARY_CONFIGURATION, index); }
    virtual void focus(int mode, int reason)
    {
        notify_(context_, SECONDARY_FOCUS, mode, static_cast<uint64_t>(reason), nullptr, 0);
    }

private:
    void emit(secondary_event event, int value)
    {
        notify_(context_, event, value, 0, nullptr, 0);
    }
    void *context_;
    secondary_notify notify_;
};

} // namespace

extern "C" void *secondary_make_video_callback(void *context, secondary_notify notify)
{
    return notify ? new VideoCallback(context, notify) : nullptr;
}

extern "C" void secondary_delete_video_callback(void *callback)
{
    delete static_cast<VideoCallback *>(callback);
}
