package io.github.usvg12.lumaport

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.material3.Text
import androidx.compose.ui.unit.dp
import androidx.xr.compose.spatial.Subspace
import androidx.xr.compose.subspace.SpatialExternalSurface
import androidx.xr.compose.subspace.StereoMode
import androidx.xr.compose.subspace.layout.SubspaceModifier
import androidx.xr.compose.subspace.layout.height
import androidx.xr.compose.subspace.layout.width

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            Text("hello")
            Subspace {
                SpatialExternalSurface(
                    stereoMode = StereoMode.SideBySide,
                    modifier = SubspaceModifier.width(1280.dp).height(720.dp),
                ) {
                    onSurfaceCreated { surface -> }
                    onSurfaceDestroyed { surface -> }
                }
            }
        }
    }
}
