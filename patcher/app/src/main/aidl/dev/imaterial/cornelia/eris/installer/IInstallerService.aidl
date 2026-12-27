package dev.imaterial.cornelia.eris.installer;

import android.os.ParcelFileDescriptor;

interface IInstallerService {
    void destroy() = 16777114;
    String installFromFds(in ParcelFileDescriptor[] fds, in String[] splitNames, in long[] splitSizes) = 1;
}
