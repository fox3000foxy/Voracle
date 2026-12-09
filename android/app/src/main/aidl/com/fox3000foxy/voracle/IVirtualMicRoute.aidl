package com.fox3000foxy.voracle;

import android.os.ParcelFileDescriptor;

interface IVirtualMicRoute {
    void arm(int uid, in ParcelFileDescriptor source) = 0;
    boolean isTargetRecording() = 1;
    ParcelFileDescriptor openPhysicalMicrophone() = 2;
    void destroy() = 16777114;
}
