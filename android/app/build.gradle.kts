plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "io.github.snatchrunner"
    compileSdk = 35

    defaultConfig {
        applicationId = "io.github.snatchrunner"
        minSdk = 26
        targetSdk = 35
        // CI passes its run number so every APK has a higher versionCode (required for
        // installing over the previous build) and a unique version name. Local builds are 0.1.0.
        val build = System.getenv("SNR_BUILD_NUMBER")?.toIntOrNull() ?: 0
        versionCode = 1 + build
        versionName = "0.1.$build"
        ndk {
            // arm64-v8a for phones such as the Galaxy S26 Ultra; x86_64 for the emulator.
            abiFilters += listOf("arm64-v8a", "x86_64")
        }
        externalNativeBuild {
            cmake {
                cppFlags += "-std=c++17"
                arguments += "-DANDROID_STL=c++_shared"
            }
        }
    }

    signingConfigs {
        getByName("debug") {
            // A fixed debug key kept in the repo, so each new debug APK installs over the
            // last one instead of needing an uninstall. Not for store releases.
            storeFile = file("../keystore/debug.keystore")
            storePassword = "android"
            keyAlias = "androiddebugkey"
            keyPassword = "android"
        }
    }

    buildTypes {
        debug {
            signingConfig = signingConfigs.getByName("debug")
        }
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
}
