plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.buffy.bridge"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.buffy.bridge"
        // Android 5.0 (API 21) and newer. The older tablet is Android 5.1.1 (API 22).
        minSdk = 21
        targetSdk = 34
        versionCode = 8
        versionName = "0.4.4"
    }

    signingConfigs {
        getByName("debug") {
            // v1 (JAR) signature is needed to install on Android 6 and 7.
            enableV1Signing = true
            enableV2Signing = true
        }
    }

    buildTypes {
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
}

dependencies {
    // No third-party libraries. Uses the Android framework and org.json only.
}
