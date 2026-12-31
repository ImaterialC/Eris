plugins {
    alias(libs.plugins.kotlin.jvm)
    alias(libs.plugins.kotlin.serialization)
}

java {
    toolchain {
        languageVersion.set(JavaLanguageVersion.of(21))
    }
    sourceCompatibility = JavaVersion.VERSION_17
    targetCompatibility = JavaVersion.VERSION_17
}

kotlin {
    compilerOptions {
        jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
    }
}

dependencies {
    implementation(project(":game-bridge"))
    implementation(libs.kotlinx.serialization.json)
    implementation(libs.arsclib)
    implementation(libs.apksig)
    implementation(libs.bcprov)
    implementation(libs.bcpkix)
    implementation(libs.coroutines.core)
    implementation(libs.okhttp)
    implementation(libs.okhttpDoh)

    testImplementation(libs.junit.jupiter)
    testRuntimeOnly(libs.junit.platform.launcher)
}

tasks.test {
    useJUnitPlatform()
}
