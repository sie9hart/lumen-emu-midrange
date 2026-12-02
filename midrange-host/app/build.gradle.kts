// Minimal host for the PS4 runtime (liblumen_android_gen4.so). No native code is built here:
// the .so files come prebuilt from the native build tree, and the SDL3 Java glue is copied
// from the same SDL3 checkout the runtime links, with its package renamed to match the
// runtime's JNI names. See ../README.md.
plugins {
    id("com.android.application")
}

fun prop(name: String): String = (findProperty(name) as String?)?.trim().orEmpty()

// Defaults follow tools/midrange-build (paths under the build user's home); -P overrides them.
val userHome: String = System.getProperty("user.home")
val lumenBuildDir = prop("lumen.buildDir").ifEmpty { "$userHome/lumen-build/android-arm64" }
val lumenNdkDir = prop("lumen.ndkDir").ifEmpty { "$userHome/ndk/29.0.14206865" }
val gen4Library = prop("lumen.gen4Library").ifEmpty {
    "$lumenBuildDir/gen4-stage/arm64-v8a/liblumen_android_gen4.so"
}
val documentsLibrary = prop("lumen.documentsLibrary").ifEmpty {
    "$lumenBuildDir/liblumen_android_documents.so"
}
val cxxSharedLibrary = prop("lumen.cxxSharedLibrary").ifEmpty {
    "$lumenNdkDir/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
}
val sdl3Dir = prop("lumen.sdl3Dir").ifEmpty { "$userHome/lumen-deps/gen4/sources/sdl3" }
val sdl3JavaDir = "$sdl3Dir/android-project/app/src/main/java/org/libsdl/app"

android {
    namespace = "it.gssoft.lumenemu.spike"
    compileSdk {
        version = release(37)
    }
    ndkVersion = "29.0.14206865"

    defaultConfig {
        // New id: never replaces another app on the phone.
        applicationId = "io.github.sie9hart.ps4midrange"
        // API 33: the FEX runtime needs native ELF TLS (android/app/src/main/cpp/CMakeLists.txt:14).
        minSdk = 33
        targetSdk = 36
        // Bump for every APK that goes to a test: game reports quote these numbers.
        versionCode = 17
        versionName = "0.4.5"
        ndk {
            abiFilters += "arm64-v8a"
        }
    }

    buildTypes {
        debug {
            // Debug key, debuggable: `adb shell run-as` can read the runtime's data directory.
        }
        release {
            // Sideload build, signed with the same local debug key.
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs {
            // Extract the libraries to nativeLibraryDir: SDLActivity.getMainSharedObject()
            // dlopens <nativeLibraryDir>/liblumen_android_gen4.so by path.
            useLegacyPackaging = true
            if (prop("lumen.keepDebugSymbols") == "true") {
                keepDebugSymbols += "**/*.so"
            }
        }
    }
}

/** Copies SDL3's Java glue and renames org.libsdl.app to org.libsdlgen4.app. */
abstract class PrepareSdlJavaTask : DefaultTask() {
    @get:Input abstract val sdlJavaDir: Property<String>
    @get:OutputDirectory abstract val outputDir: DirectoryProperty

    @TaskAction
    fun generate() {
        val source = File(sdlJavaDir.get())
        val files = source.listFiles { file -> file.name.endsWith(".java") }?.sortedBy { it.name }
        if (files.isNullOrEmpty()) {
            throw GradleException("SDL3 Java sources not found in $source (set -Plumen.sdl3Dir)")
        }
        val target = outputDir.get().asFile.resolve("org/libsdlgen4/app")
        target.deleteRecursively()
        target.mkdirs()
        for (file in files) {
            // The PS4 runtime's SDL3 copy registers its natives under org/libsdlgen4/app
            // (source/gen4/externals/CMakeLists.txt:121-127).
            target.resolve(file.name).writeText(
                file.readText().replace("org.libsdl.app", "org.libsdlgen4.app"))
        }
    }
}

/** Stages the prebuilt runtime libraries as arm64-v8a jniLibs. */
abstract class StageNativeLibsTask : DefaultTask() {
    @get:Input abstract val libraries: ListProperty<String>
    @get:Input abstract val libraryDir: Property<String>
    @get:OutputDirectory abstract val outputDir: DirectoryProperty

    @TaskAction
    fun stage() {
        val required = listOf("libc++_shared.so", "liblumen_android_documents.so",
            "liblumen_android_gen4.so")
        val sources: List<File> = if (libraryDir.get().isNotEmpty()) {
            val dir = File(libraryDir.get())
            (dir.listFiles { file -> file.name.endsWith(".so") }?.toList() ?: emptyList())
        } else {
            libraries.get().map { File(it) }
        }
        val names = sources.map { it.name }
        val missing = required.filter { it !in names } +
            sources.filter { !it.isFile }.map { it.path }
        if (missing.isNotEmpty()) {
            throw GradleException("Missing native libraries: ${missing.joinToString()} " +
                "(build the native runtime first, or set -Plumen.nativeLibDir / -Plumen.buildDir)")
        }
        val abi = outputDir.get().asFile.resolve("arm64-v8a")
        abi.deleteRecursively()
        abi.mkdirs()
        for (file in sources) {
            val header = file.inputStream().use { stream -> ByteArray(20).also { stream.read(it) } }
            val elf = header[0] == 0x7f.toByte() && header[1] == 'E'.code.toByte() &&
                header[2] == 'L'.code.toByte() && header[3] == 'F'.code.toByte()
            val aarch64 = header[18] == 0xb7.toByte() && header[19] == 0.toByte()
            if (!elf || header[4] != 2.toByte() || !aarch64) {
                throw GradleException("${file.path} is not a 64-bit AArch64 ELF library")
            }
            file.copyTo(abi.resolve(file.name), overwrite = true)
        }
    }
}

val prepareSdlJava = tasks.register<PrepareSdlJavaTask>("prepareSdlJava") {
    sdlJavaDir.set(sdl3JavaDir)
    outputDir.set(layout.buildDirectory.dir("generated/sdlgen4/java"))
    outputs.upToDateWhen { false }
}

val stageNativeLibs = tasks.register<StageNativeLibsTask>("stageNativeLibs") {
    libraries.set(listOf(cxxSharedLibrary, documentsLibrary, gen4Library))
    libraryDir.set(prop("lumen.nativeLibDir"))
    outputDir.set(layout.buildDirectory.dir("generated/lumenJniLibs"))
    outputs.upToDateWhen { false }
}

androidComponents {
    onVariants { variant ->
        variant.sources.java?.addGeneratedSourceDirectory(prepareSdlJava, PrepareSdlJavaTask::outputDir)
        variant.sources.jniLibs?.addGeneratedSourceDirectory(stageNativeLibs, StageNativeLibsTask::outputDir)
    }
}
