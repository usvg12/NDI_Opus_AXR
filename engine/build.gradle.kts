plugins {
    alias(libs.plugins.android.library)
    alias(libs.plugins.kotlin.serialization)
}

android {
    namespace = "io.github.usvg12.lumaport.engine"
    compileSdk { version = release(37) { minorApiLevel = 2 } }
    ndkVersion = "29.0.14206865"
    defaultConfig {
        minSdk = 34
        consumerProguardFiles("consumer-rules.pro")
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        // Optimized in debug builds too. Without that it could not keep up with the pictures.
        externalNativeBuild { cmake { arguments += listOf("-DANDROID_STL=c++_shared", "-DCMAKE_BUILD_TYPE=RelWithDebInfo") } }
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
    }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "4.1.2" } }
    testOptions {
        unitTests {
            isIncludeAndroidResources = true
            isReturnDefaultValues = true
        }
    }
}

dependencies {
    api(libs.coroutines.core)
    implementation(libs.serialization.json)

    testImplementation(libs.junit)
    testImplementation(libs.truth)
    testImplementation(libs.coroutines.test)
    testImplementation(libs.robolectric)
    testImplementation(libs.androidx.test.core)

    // Tests that run on a headset or an emulator.
    androidTestImplementation(libs.junit)
    androidTestImplementation(libs.truth)
    androidTestImplementation(libs.androidx.test.runner)
    androidTestImplementation(libs.androidx.test.ext.junit)
}

// Unit tests exercise the real engine, built for this computer from the same sources. It needs a C++20
// compiler; everything else comes with the Android SDK. The app's tests use it too.
val hostEngineDir = layout.buildDirectory.dir("host-engine")
val buildHostEngine = tasks.register<Exec>("buildHostEngine") {
    description = "Builds the native engine and a fake NDI library for this computer."
    val sources = layout.projectDirectory.dir("src/main/cpp")
    val cmake = androidComponents.sdkComponents.sdkDirectory.map { it.dir("cmake/4.1.2/bin") }
    val ndk = androidComponents.sdkComponents.ndkDirectory
    inputs.dir(sources).withPathSensitivity(PathSensitivity.RELATIVE)
    outputs.dir(hostEngineDir)
    val script = """
        set -e
        "${'$'}CMAKE_DIR/cmake" -S "${'$'}SOURCES" -B "${'$'}OUTPUT" -G Ninja -DCMAKE_MAKE_PROGRAM="${'$'}CMAKE_DIR/ninja"
        "${'$'}CMAKE_DIR/cmake" --build "${'$'}OUTPUT" --target lumaport_engine fake_ndi
    """.trimIndent()
    commandLine("sh", "-c", script)
    environment("SOURCES", sources.asFile.path)
    environment("OUTPUT", hostEngineDir.get().asFile.path)
    environment("CMAKE_DIR", cmake.get().asFile.path)
    environment("ANDROID_NDK_HOME", ndk.get().asFile.path)
}

tasks.withType<Test>().configureEach {
    dependsOn(buildHostEngine)
    // Changes in the native code are a reason to run these tests again.
    inputs.files(fileTree(hostEngineDir) { include("tests/*.so") }).withPropertyName("hostEngine").withPathSensitivity(PathSensitivity.RELATIVE)
    systemProperty("java.library.path", hostEngineDir.get().dir("tests").asFile.path)
    systemProperty("lp.fakeNdi", hostEngineDir.get().file("tests/libfake_ndi.so").asFile.path)
    // Where Robolectric gets Android from. Maven Central itself often refuses shared computers, such as GitHub's.
    systemProperty("robolectric.dependency.repo.url", "https://maven-central.storage-download.googleapis.com/maven2")
    environment("LP_FAKE_NDI_SOURCES", "STUDIO (Camera 1)=10.0.0.5:5961;OB VAN (Rig SBS)=10.0.0.6:5961")
    // A native library belongs to one class loader, and Robolectric brings its own.
    forkEvery = 1
}
