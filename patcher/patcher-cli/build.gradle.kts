plugins {
    alias(libs.plugins.kotlin.jvm)
    alias(libs.plugins.kotlin.serialization)
    alias(libs.plugins.shadow)
    application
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

application {
    mainClass.set("dev.imaterial.cornelia.eris.cli.MainKt")
}

dependencies {
    implementation(project(":patcher-core"))
    implementation(libs.kotlinx.serialization.json)
    implementation(libs.arsclib)
}

tasks.shadowJar {
    archiveBaseName.set("eris-patcher-cli")
    archiveClassifier.set("")
    archiveVersion.set("")
    mergeServiceFiles()
    exclude("META-INF/*.SF", "META-INF/*.DSA", "META-INF/*.RSA")
}
