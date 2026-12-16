#import <AVFoundation/AVFoundation.h>
#include <dispatch/dispatch.h>

#include "permission.h"

namespace tp2 {

static std::string status_name(AVAuthorizationStatus s) {
    switch (s) {
        case AVAuthorizationStatusAuthorized:    return "authorized";
        case AVAuthorizationStatusDenied:        return "denied";
        case AVAuthorizationStatusRestricted:    return "restricted";
        case AVAuthorizationStatusNotDetermined: return "notDetermined";
    }
    return "unknown";
}

std::string microphone_authorization() {
    return status_name([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]);
}

bool microphone_request_supported() { return true; }

std::string request_microphone_access() {
    if ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] != AVAuthorizationStatusNotDetermined)
        return microphone_authorization();
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                             completionHandler:^(BOOL) { dispatch_semaphore_signal(done); }];
    dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_SEC));
    return microphone_authorization();
}

}  // namespace tp2
