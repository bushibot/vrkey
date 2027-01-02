plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

// keep Gradle/CMake scratch off the FUSE share when the build container passes -PvrkeyOut
(project.findProperty("vrkeyOut") as String?)?.let {
    layout.buildDirectory.set(file("$it/${project.name}"))
}

android {
    namespace = "com.walkerpad.vrkey"
    compileSdk = 36
    ndkVersion = project.findProperty("vrkeyNdk") as String? ?: "27.3.13750724"

    defaultConfig {
        applicationId = "com.walkerpad.vrkey"
        minSdk = 29          // PICO 4 is Android 10
        targetSdk = 32       // PICO OS 5 refuses to grant some permissions above this
        versionCode = 1
        versionName = "0.2-alpha"
        ndk { abiFilters += "arm64-v8a" }
        externalNativeBuild { cmake { arguments += listOf("-DANDROID_STL=c++_static") } }
    }

    buildFeatures { prefab = true }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "3.22.1" } }
    buildTypes {
        release { isMinifyEnabled = false }
        debug   { isJniDebuggable = true }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

// the build container ships JDK 21; target 17 bytecode rather than demanding a JDK 17 toolchain
kotlin {
    compilerOptions { jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17) }
}

dependencies {
    implementation("org.khronos.openxr:openxr_loader_for_android:1.1.49")
    implementation("androidx.media3:media3-exoplayer:1.11.2")
    implementation("androidx.media3:media3-datasource:1.11.2")
    implementation("androidx.media3:media3-common:1.11.2")
}
