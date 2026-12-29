import java.util.Properties

plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.kotlin.serialization)
    alias(libs.plugins.roborazzi)
}

// Signing keys stay out of the repository. Without them a release build is signed like a debug one: fine to install
// by hand, not for a store.
val signingProperties = rootProject.file("keystore.properties").takeIf { it.exists() }
    ?.let { file -> Properties().apply { file.inputStream().use(::load) } }

android {
    namespace = "io.github.usvg12.lumaport"
    compileSdk { version = release(37) { minorApiLevel = 2 } }
    ndkVersion = "29.0.14206865"  // The same as the engine's. It strips the libraries.
    defaultConfig {
        applicationId = "io.github.usvg12.lumaport"
        minSdk = 34
        // From 37 on, the local network needs a permission that has to be asked for: ACCESS_LOCAL_NETWORK.
        targetSdk = 36
        versionCode = 1
        versionName = "1.0.0"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        // Other libraries support more, but there the app would start without its engine.
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
    }
    signingConfigs {
        if (signingProperties != null) create("release") {
            storeFile = rootProject.file(signingProperties.getProperty("storeFile"))
            storePassword = signingProperties.getProperty("storePassword")
            keyAlias = signingProperties.getProperty("keyAlias")
            keyPassword = signingProperties.getProperty("keyPassword")
        }
    }
    buildTypes {
        // An app of its own, so that trying something out leaves the one in use alone, with its settings and NDI library.
        debug { applicationIdSuffix = ".debug" }
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
            signingConfig = signingConfigs.findByName("release") ?: signingConfigs.getByName("debug")
        }
    }
    buildFeatures {
        compose = true
        buildConfig = true
    }
    testOptions {
        unitTests.isIncludeAndroidResources = true
    }
    lint {
        warningsAsErrors = true
        // New versions of libraries appear all the time. That must not break a build that worked yesterday.
        disable += listOf("GradleDependency", "NewerVersionAvailable", "AndroidGradlePluginVersion", "OldTargetApi")
    }
}

dependencies {
    implementation(project(":engine"))
    implementation(platform(libs.compose.bom))
    implementation(libs.compose.ui)
    implementation(libs.compose.foundation)
    implementation(libs.compose.material3)
    implementation(libs.activity.compose)
    implementation(libs.core.ktx)
    implementation(libs.lifecycle.runtime.compose)
    implementation(libs.coroutines.android)
    implementation(libs.serialization.json)
    implementation(libs.xr.runtime)
    implementation(libs.xr.scenecore)
    implementation(libs.xr.arcore)
    implementation(libs.xr.compose)

    debugImplementation(libs.compose.ui.test.manifest)
    testImplementation(libs.junit)
    testImplementation(libs.truth)
    testImplementation(libs.coroutines.test)
    testImplementation(libs.robolectric)
    testImplementation(libs.androidx.test.core)
    testImplementation(libs.androidx.test.ext.junit)
    testImplementation(platform(libs.compose.bom))
    testImplementation(libs.compose.ui.test.junit4)
    testImplementation(libs.roborazzi)
    testImplementation(libs.roborazzi.compose)
    testImplementation(libs.xr.runtime.testing)
    testImplementation(libs.xr.scenecore.testing)
    testImplementation(libs.xr.arcore.testing)
    testImplementation(libs.xr.compose.testing)

    // Tests that run on a headset or an emulator.
    androidTestImplementation(libs.junit)
    androidTestImplementation(libs.truth)
    androidTestImplementation(libs.androidx.test.core)
    androidTestImplementation(libs.androidx.test.runner)
    androidTestImplementation(libs.androidx.test.ext.junit)
}

// The app's tests run against the real engine, built for this computer.
val hostEngine = project(":engine").layout.buildDirectory.dir("host-engine/tests")
tasks.withType<Test>().configureEach {
    dependsOn(":engine:buildHostEngine")
    inputs.files(fileTree(hostEngine) { include("*.so") }).withPropertyName("hostEngine").withPathSensitivity(PathSensitivity.RELATIVE)
    systemProperty("java.library.path", hostEngine.get().asFile.path)
    systemProperty("lp.fakeNdi", hostEngine.get().file("libfake_ndi.so").asFile.path)
    environment("LP_FAKE_NDI_SOURCES", "STUDIO (Camera 1)=10.0.0.5:5961;STUDIO (Camera 2)=10.0.0.5:5962;OB VAN (Rig SBS)=10.0.0.6:5961")
    // Where Robolectric gets Android from. Maven Central itself often refuses shared computers, such as GitHub's.
    systemProperty("robolectric.dependency.repo.url", "https://maven-central.storage-download.googleapis.com/maven2")
    systemProperty("robolectric.graphicsMode", "NATIVE")
    systemProperty("robolectric.pixelCopyRenderMode", "hardware")
    maxHeapSize = "2g"
    // A native library belongs to one class loader, and Robolectric brings its own.
    forkEvery = 1
    // Each class draws with a graphics processor made of software, which keeps about two processor cores busy.
    maxParallelForks = (Runtime.getRuntime().availableProcessors() / 2).coerceAtLeast(1)
}
