/*
 * The original parser can unwind through the callback. A C++ scope keeps
 * the thread slot free of pointers to a retired route even on that path.
 */
#include <pthread.h>
#include <stdint.h>

struct shared_ref;
typedef int (*route_fn)(void *, uint8_t, uint16_t, const shared_ref *);

namespace {
class MediaThreadContext {
public:
    MediaThreadContext(pthread_key_t key, void *value)
        : key_(key), previous_(pthread_getspecific(key)),
          installed_(pthread_setspecific(key, value) == 0) {}
    ~MediaThreadContext() {
        if (installed_) (void)pthread_setspecific(key_, previous_);
    }

private:
    pthread_key_t key_;
    void *previous_;
    bool installed_;
};
}

extern "C" int aa_companion_media_call(pthread_key_t key, void *context, route_fn route,
                                        void *endpoint, uint8_t channel, uint16_t kind,
                                        const shared_ref *ref)
{
    MediaThreadContext current(key, context);
    return route(endpoint, channel, kind, ref);
}
