plugins {
    id("com.android.application")
}

android {
    namespace = "org.recomp3ds.mm3d"
    compileSdk = 35
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "org.recomp3ds.mm3d"
        minSdk = 30
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                // OBRIGATÓRIO: Vulkan (volk + libadrenotools/Turnip) deve permanecer ON por padrão.
                val enableVulkan = (project.findProperty("RECOMP_VULKAN") as String?) ?: "ON"
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DGAME=mm3d",
                    "-DRECOMP_VULKAN=$enableVulkan",
                    "-DRECOMP_GAMECODE_PREBUILT=${rootProject.projectDir}/../build-android-arm64/libmm3d_gamecode_arm64.a"
                )
            }
        }
    }

    val sdlJavaDir = file("../../external/SDL/android-project/app/src/main/java")
    if (sdlJavaDir.exists()) {
        sourceSets["main"].java.srcDir(sdlJavaDir)
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1+"
        }
    }
}

dependencies {
    implementation("org.apache.commons:commons-compress:1.26.2")
    implementation("org.tukaani:xz:1.9")
}
