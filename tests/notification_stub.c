/* Host-only stub; this is not evidence of notification API behavior on PS5. */
#include <stddef.h>
#include <stdlib.h>

int sceKernelSendNotificationRequest(int type, void *request, size_t size, int flags)
{
    (void)type;
    (void)request;
    (void)size;
    (void)flags;
    const char *result = getenv("PS5PCGL_TEST_NOTIFICATION_RESULT");
    return result ? atoi(result) : 0;
}
