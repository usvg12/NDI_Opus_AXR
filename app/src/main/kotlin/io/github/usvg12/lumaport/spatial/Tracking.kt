package io.github.usvg12.lumaport.spatial

import android.util.Log
import androidx.xr.arcore.RenderViewpoint
import androidx.xr.runtime.Config
import androidx.xr.runtime.DeviceTrackingMode
import androidx.xr.runtime.Session
import androidx.xr.runtime.SessionConfigureSuccess
import androidx.xr.runtime.math.IntSize2d
import androidx.xr.scenecore.PerceivedResolutionResult
import androidx.xr.scenecore.SurfaceEntity

const val HEAD_TRACKING = "android.permission.HEAD_TRACKING"
private const val TAG = "Tracking"

/** Starts following where the user is and looks. Needs [HEAD_TRACKING]. Returns whether that works here. */
fun Session.trackHead(): Boolean = try {
    config.deviceTracking == DeviceTrackingMode.SPATIAL ||
        configure(Config.Builder(config).setDeviceTracking(DeviceTrackingMode.SPATIAL).build()) is SessionConfigureSuccess
} catch (e: RuntimeException) {  // Not allowed, not supported, or the session is just ending.
    Log.w(TAG, "No head tracking", e)
    false
}

/** How many pixels of the display the entity covers, if that can be known. */
fun Session.pixelsCoveredBy(entity: SurfaceEntity): IntSize2d? = try {
    if (config.deviceTracking != DeviceTrackingMode.SPATIAL) null
    else (entity.getPerceivedResolution(RenderViewpoint.left(this)) as? PerceivedResolutionResult.Success)?.perceivedResolution
} catch (e: RuntimeException) {  // The display is not ready yet, or tracking has just been withdrawn.
    Log.d(TAG, "The size of the picture is not known", e)
    null
}
