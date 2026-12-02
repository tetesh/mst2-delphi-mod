#include <stdint.h>
extern "C" long write(int, const void *, unsigned long);
#define MARK(s) ((void)write(1, "PROBE " s "\n", sizeof("PROBE " s "\n") - 1))

namespace {
/* Independent cluster input callback. handleInputFeedback calls vtable[2];
 * the InputSource dtor releases via vtable[1]. No MOST, no forwarding to the
 * main channel. Records that feedback arrived so the trace can show the input
 * service is live; it never injects input into the stock path. */
class InputCallback {
public:
    explicit InputCallback(bool quiet) : quiet_(quiet) {}
    virtual ~InputCallback()
    {
        if (!quiet_)
            MARK("CLUSTER_INPUT_CALLBACK_DESTROYED");
    }
    virtual void feedback(const void *fb)
    {
        (void)fb;
        if (!quiet_)
            MARK("CLUSTER_INPUT_FEEDBACK");
    }
private:
    bool quiet_;
};
} // namespace

extern "C" void *probe_make_input_callback(void) { return new InputCallback(false); }
extern "C" void *probe_make_input_callback_quiet(void) { return new InputCallback(true); }
extern "C" void probe_delete_input_callback(void *callback) { delete static_cast<InputCallback *>(callback); }
