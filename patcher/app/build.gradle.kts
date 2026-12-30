plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.kotlin.serialization)
}

val includeSenbei = providers.gradleProperty("erisIncludeSenbei").orElse("true").get().toBooleanStrict()
val runtimePath = providers.gradleProperty("erisRuntimeLibPath")
val runtime = file(runtimePath.orNull ?: "../../runtime/build-arm64/liberis.so")
val senbei = file(providers.gradleProperty("erisSenbeiJniPath").orNull
    ?: "../senbei-bridge/target/aarch64-linux-android/release/libsenbei_jni.so")

val runtimeCmake = file("../../runtime/CMakeLists.txt")
val detectedRuntimeVersion = if (runtimeCmake.isFile) {
    Regex("""project\(eris\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)""")
        .find(runtimeCmake.readText())?.groupValues?.get(1) ?: "0.1.0"
} else "0.1.0"

val appVersionCode = providers.gradleProperty("erisVersionCode").orNull?.toIntOrNull() ?: 1
val appVersionName = providers.gradleProperty("erisVersionName").orNull?.takeIf { it.isNotBlank() } ?: detectedRuntimeVersion
val appChannel = providers.gradleProperty("erisAppChannel").orNull?.takeIf { it.isNotBlank() } ?: "local"
val appGitSha = providers.gradleProperty("erisGitSha").orNull?.takeIf { it.isNotBlank() } ?: "local"

fun quoteBuildConfig(value: String): String =
    "\"" + value.replace("\\", "\\\\").replace("\"", "\\\"") + "\""

val signingStorePath = providers.gradleProperty("erisSigningStoreFile")
    .orElse(providers.environmentVariable("ERIS_ANDROID_KEYSTORE_FILE")).orNull
val signingStoreFile = signingStorePath?.takeIf { it.isNotBlank() }?.let(::file)?.takeIf { it.isFile }

// A plain task (not Copy/Sync) also runs its guard when the source is absent.
fun stageNative(name: String, source: File, output: String, required: Boolean, hint: String) =
    tasks.register(name) {
        val target = layout.buildDirectory.file("generated/$output")
        inputs.files(source)
        inputs.property("required", required)
        outputs.file(target)
        doFirst {
            val dest = target.get().asFile
            if (source.isFile) {
                dest.parentFile.mkdirs()
                source.copyTo(dest, overwrite = true)
            } else {
                check(!dest.exists() || dest.delete())
                val message = "Missing $source. $hint"
                if (required) throw GradleException(message)
                logger.warn(message)
            }
        }
    }

val stageRuntime = stageNative("stageErisRuntimeAsset", runtime,
    "erisRuntimeAssets/runtime/arm64-v8a/liberis.so", runtimePath.isPresent,
    "Set -PerisRuntimeLibPath or select a custom runtime in Patcher.")
val stageSenbei = if (includeSenbei) stageNative("stageSenbeiJni", senbei,
    "senbeiJniLibs/arm64-v8a/libsenbei_jni.so", true,
    "Set -PerisSenbeiJniPath or build with -PerisIncludeSenbei=false.") else null

val bridgeResources = project(":game-bridge").layout.buildDirectory.dir("generated/bridgeResources")

android {
    namespace = "dev.imaterial.cornelia.eris"
    compileSdk = 36
    defaultConfig {
        applicationId = "dev.imaterial.cornelia.eris"
        minSdk = 24
        targetSdk = 36
        versionCode = appVersionCode
        versionName = appVersionName
        ndk.abiFilters += "arm64-v8a"
        buildConfigField("boolean", "INCLUDE_SENBEI", includeSenbei.toString())
        buildConfigField("String", "ERIS_RUNTIME_VERSION", quoteBuildConfig(detectedRuntimeVersion))
        buildConfigField("String", "APP_CHANNEL", quoteBuildConfig(appChannel))
        buildConfigField("String", "GIT_SHA", quoteBuildConfig(appGitSha))
        val gamePin = providers.gradleProperty("erisTrackBSignerSha256").orElse("").get().trim().lowercase()
        require(gamePin.isEmpty() || gamePin.matches(Regex("[0-9a-f]{64}"))) { "Invalid erisTrackBSignerSha256" }
        buildConfigField("String", "TRACK_B_SIGNER_SHA256", quoteBuildConfig(gamePin))
    }
    buildFeatures {
        compose = true
        buildConfig = true
        aidl = true
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
        isCoreLibraryDesugaringEnabled = true
    }
    sourceSets.named("main") {
        // Package the bridge as a Java resource. R8 cannot consume a JAR containing DEX.
        // Compile the shared downloader without passing the DEX-bearing bridge JAR to R8.
        java.srcDir(project(":game-bridge").file("src/main/java"))
        resources.srcDir(bridgeResources.get().asFile)
        assets.srcDir(layout.buildDirectory.dir("generated/erisRuntimeAssets").get().asFile)
        if (includeSenbei) jniLibs.srcDir(layout.buildDirectory.dir("generated/senbeiJniLibs").get().asFile)
    }
    packaging {
        jniLibs.useLegacyPackaging = false
        resources.excludes += setOf(
            "META-INF/BC*.DSA", "META-INF/BC*.SF", "META-INF/BC*.RSA",
            "META-INF/VERSIONS.MF", "META-INF/DEPENDENCIES", "META-INF/INDEX.LIST",
            "META-INF/LICENSE*", "META-INF/NOTICE*", "META-INF/versions/**/OSGI-INF/**"
        )
    }
    if (signingStoreFile != null) {
        signingConfigs {
            create("release") {
                storeFile = signingStoreFile
                storePassword = providers.gradleProperty("erisSigningStorePassword")
                    .orElse(providers.environmentVariable("ERIS_ANDROID_KEYSTORE_PASSWORD")).orNull
                keyAlias = providers.gradleProperty("erisSigningKeyAlias")
                    .orElse(providers.environmentVariable("ERIS_ANDROID_KEY_ALIAS")).orNull
                keyPassword = providers.gradleProperty("erisSigningKeyPassword")
                    .orElse(providers.environmentVariable("ERIS_ANDROID_KEY_PASSWORD")).orNull
            }
        }
    }
    buildTypes.named("release") {
        isMinifyEnabled = true
        isShrinkResources = true
        proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        if (signingStoreFile != null) {
            signingConfig = signingConfigs.getByName("release")
        }
    }
}

tasks.named("preBuild") {
    dependsOn(":game-bridge:stageBridgeDexResource", stageRuntime)
    stageSenbei?.let { dependsOn(it) }
}

// ARSCLib 1.3.1 embeds JVM copies of Android's XML APIs. R8 can rename those
// interfaces even though Resources.getXml() returns a framework implementation.
// Filter the app's copy only. The JVM core and CLI need the original JAR.
val arsclibInput = configurations.create("arsclibInput") {
    isCanBeConsumed = false
    isCanBeResolved = true
    isTransitive = false
}
val androidArsclib = tasks.register<Zip>("prepareAndroidArsclib") {
    archiveFileName.set("arsclib-android.jar")
    destinationDirectory.set(layout.buildDirectory.dir("generated/arsclib"))
    from(zipTree(arsclibInput.elements.map { it.single().asFile }))
    exclude(
        "org/xmlpull/v1/**",
        "android/content/res/XmlResourceParser.class",
        "android/util/AttributeSet.class",
    )
}

dependencies {
    implementation(project(":patcher-core")) {
        exclude(module = "game-bridge")
        exclude(group = "io.github.reandroid", module = "ARSCLib")
    }
    add(arsclibInput.name, libs.arsclib)
    implementation(files(androidArsclib))
    implementation(platform(libs.compose.bom))
    implementation(libs.compose.ui)
    implementation("androidx.compose.animation:animation")
    implementation(libs.compose.material3)
    implementation(libs.androidx.core)
    implementation(libs.androidx.activity)
    implementation(libs.androidx.lifecycle)
    implementation(libs.androidx.viewmodel)
    implementation(libs.androidx.documentfile)
    implementation(libs.kotlinx.serialization.json)
    implementation(libs.coroutines.android)
    implementation(libs.shizuku.api)
    implementation(libs.shizuku.provider)
    implementation(libs.bcprov)
    implementation(libs.okhttp)
    testImplementation("junit:junit:4.13.2")
    coreLibraryDesugaring("com.android.tools:desugar_jdk_libs:2.1.5")
}
