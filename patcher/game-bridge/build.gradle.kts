import org.gradle.api.GradleException
import org.gradle.api.tasks.JavaExec
import org.gradle.api.tasks.compile.JavaCompile
import java.io.File

plugins {
    java
}

java {
    toolchain {
        languageVersion.set(JavaLanguageVersion.of(21))
    }
    sourceCompatibility = JavaVersion.VERSION_17
    targetCompatibility = JavaVersion.VERSION_17
}

val bridgeSrcDir = file("src/bridge/java")
val bridgeClassesDir = layout.buildDirectory.dir("bridge/classes")
val bridgeDexDir = layout.buildDirectory.dir("bridge/dex")
val bridgeResourcesDir = layout.buildDirectory.dir("generated/bridgeResources")

fun resolveAndroidSdkDir(): File {
    val localProps = rootProject.file("local.properties")
    val fromLocal = if (localProps.isFile) {
        localProps.readLines()
            .firstOrNull { it.startsWith("sdk.dir=") }
            ?.substringAfter("sdk.dir=")
            ?.trim()
    } else null
    val fromEnv = System.getenv("ANDROID_HOME") ?: System.getenv("ANDROID_SDK_ROOT")
    val resolved = fromLocal ?: fromEnv
        ?: throw GradleException(
            "game-bridge: Android SDK not found. Set ANDROID_HOME / ANDROID_SDK_ROOT or patcher/local.properties (sdk.dir=...)."
        )
    return File(resolved)
}

fun resolvePlatformJar(sdkDir: File): File {
    val platformsDir = File(sdkDir, "platforms")
    val preferred = listOf("android-36", "android-35", "android-34")
        .map { File(platformsDir, it) }
        .firstOrNull { File(it, "android.jar").isFile }
    val fallback = platformsDir.listFiles()
        ?.filter { it.isDirectory && File(it, "android.jar").isFile }
        ?.maxByOrNull { it.name }
    val selected = preferred ?: fallback
        ?: throw GradleException("game-bridge: no android.jar found under $platformsDir")
    return File(selected, "android.jar")
}

fun resolveD8Jar(sdkDir: File): File {
    val buildToolsDir = File(sdkDir, "build-tools")
    val preferred = File(buildToolsDir, "36.0.0/lib/d8.jar").takeIf { it.isFile }
    val fallback = buildToolsDir.listFiles()
        ?.filter { it.isDirectory && File(it, "lib/d8.jar").isFile }
        ?.maxByOrNull { it.name }
        ?.let { File(it, "lib/d8.jar") }
    return preferred ?: fallback
        ?: throw GradleException("game-bridge: no lib/d8.jar found under $buildToolsDir")
}

val androidSdkDir: File = resolveAndroidSdkDir()
val androidPlatformJar: File = resolvePlatformJar(androidSdkDir)
val androidD8Jar: File = resolveD8Jar(androidSdkDir)

val compileBridgeJava = tasks.register<JavaCompile>("compileBridgeJava") {
    source(bridgeSrcDir, file("src/main/java"))
    include("**/*.java")
    classpath = files(androidPlatformJar)
    destinationDirectory.set(bridgeClassesDir)
    sourceCompatibility = "17"
    targetCompatibility = "17"
    options.encoding = "UTF-8"
}

val dexBridge = tasks.register<JavaExec>("dexBridge") {
    dependsOn(compileBridgeJava)
    mainClass.set("com.android.tools.r8.D8")
    classpath = files(androidD8Jar)

    val classesDirProp = bridgeClassesDir
    val dexDirProp = bridgeDexDir
    val platformJarFile = androidPlatformJar

    inputs.dir(classesDirProp)
    outputs.dir(dexDirProp)

    doFirst {
        val dexOut = dexDirProp.get().asFile
        dexOut.mkdirs()
        val classFiles = classesDirProp.get().asFile
            .walkTopDown()
            .filter { it.isFile && it.name.endsWith(".class") }
            .sortedBy { it.path }
            .toList()
        if (classFiles.isEmpty()) {
            throw GradleException("game-bridge: no compiled .class files found")
        }
        setArgs(
            listOf(
                "--release",
                "--min-api", "24",
                "--lib", platformJarFile.absolutePath,
                "--output", dexOut.absolutePath,
            ) + classFiles.map { it.absolutePath }
        )
    }
}

val stageBridgeDexResource = tasks.register<Copy>("stageBridgeDexResource") {
    dependsOn(dexBridge)
    from(bridgeDexDir) {
        include("classes.dex")
        rename { "eris-bridge.dex" }
    }
    into(bridgeResourcesDir.map { it.dir("dev/imaterial/cornelia/eris/bridge") })
}

sourceSets.named("main") {
    resources.srcDir(bridgeResourcesDir)
}

tasks.named("processResources") {
    dependsOn(stageBridgeDexResource)
}
