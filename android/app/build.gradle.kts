plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.example.revrelay"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.example.revrelay"
        minSdk = 26
        targetSdk = 34
        versionCode = 12
        versionName = "1.6.2"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}
// No third-party dependencies: only the Android framework is used.
