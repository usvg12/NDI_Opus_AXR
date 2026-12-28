plugins {
    alias(libs.plugins.android.library)
}

android {
    namespace = "io.github.usvg12.lumaport.engine"
    compileSdk { version = release(37) { minorApiLevel = 2 } }
    ndkVersion = "29.0.14206865"
    defaultConfig {
        minSdk = 34
        externalNativeBuild { cmake { arguments += listOf("-DANDROID_STL=c++_shared") } }
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
    }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "4.1.2" } }
}
