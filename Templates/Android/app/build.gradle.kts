import com.android.build.api.artifact.SingleArtifact
import javax.inject.Inject

plugins {
    id("com.android.application") version "9.4.1"
}

abstract class StageForgeAssets : DefaultTask() {
    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val pathStatement: RegularFileProperty

    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val gpuData: RegularFileProperty

    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val gpuConfig: RegularFileProperty

    @get:Optional
    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val compiledShaders: DirectoryProperty

    @get:Optional
    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val compiledAssets: DirectoryProperty

    @get:Input
    abstract val compiledAssetFiles: SetProperty<String>

    @get:Input
    abstract val inputSources: SetProperty<String>

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val projectAssets: ConfigurableFileCollection

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val projectConfig: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDirectory: DirectoryProperty

    @get:Inject
    abstract val files: FileSystemOperations

    @TaskAction
    fun stage() {
        // 同一 NTFS 目录项可有不同大小写拼写。变体的生成目录只在任务失效时重建，
        // 避免 Sync 清除旧拼写时同时移除刚写入的新目录项。
        files.delete { delete(outputDirectory) }
        files.sync {
            into(outputDirectory)
            from(pathStatement)
            into("GPUCfg") {
                from(gpuData) { rename { "gpu.data" } }
                from(gpuConfig)
            }
            if (compiledShaders.isPresent) into("CompiledShaders") {
                from(compiledShaders)
            }
            for (member in compiledAssetFiles.get()) {
                from(compiledAssets.file(member)) {
                    into("CompiledAssets/" + member.substringBeforeLast('/'))
                    rename { member.substringAfterLast('/') }
                }
            }
            into("Assets") {
                from(projectAssets)
                exclude { it.relativePath.pathString in inputSources.get() }
            }
            into("Config") { from(projectConfig) }
        }
    }
}

val panguLinkMode = providers.gradleProperty("panguLinkMode").orElse("Monolithic").get()
require(panguLinkMode == "Monolithic" || panguLinkMode == "Modular") {
    "panguLinkMode must be Monolithic or Modular"
}

val engine = rootProject.layout.projectDirectory.dir("../..")
val androidTemplate = rootProject.layout.projectDirectory
val selectedProject = providers.gradleProperty("panguProject").orNull?.let {
    val input = file(it).canonicalFile
    val directory = if (input.name == "Project.toml") input.parentFile else input
    require(directory.resolve("Project.toml").isFile) { "Missing Project.toml in $directory" }
    directory
}
val projectName = selectedProject?.let { directory ->
    val manifest = directory.resolve("Project.toml")
    val name = providers.exec {
        commandLine(
            "python", "-c",
            "import pathlib, sys, tomllib; " +
                "print(tomllib.loads(pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'))['project']['name'])",
            manifest.absolutePath,
        )
    }.standardOutput.asText.get().trim()
    require(name.matches(Regex("[A-Za-z0-9_-]+"))) { "Invalid project.name in $manifest" }
    name
}
val projectApplicationId = projectName?.let { name ->
    val segment = name.lowercase().replace('-', '_')
    "org.panguengine.${if (segment.first().isLetter()) segment else "p_$segment"}"
}
val nativeEntry = if (selectedProject == null) "PanguPresentationCheck" else "PanguPackagedGame"
val presentationProbe = providers.gradleProperty("panguPresentationProbe").orNull == "true"
require(!presentationProbe || selectedProject != null) { "panguPresentationProbe requires panguProject." }
val apkProjectName = projectName?.let { name ->
    name.split('-', '_').joinToString("") { it.replaceFirstChar(Char::uppercaseChar) }.ifEmpty { name }
} ?: nativeEntry
for (oldSceneOption in listOf("panguIndexedMesh", "panguMeshTransform")) {
    require(providers.gradleProperty(oldSceneOption).orNull != "true") {
        "$oldSceneOption is retired. Build OriginGame with -PpanguProject and select the scene at launch."
    }
}
val gradleBuildRoot = if (selectedProject == null) engine.dir("Build/Android/Tests/PresentationCheck/Gradle/$panguLinkMode")
    else layout.projectDirectory.dir(selectedProject.resolve("Build/Android/Gradle/$panguLinkMode").absolutePath)
// Gradle 在读取构建脚本前打开任务历史。校验它的真实位置也覆盖 IDE、gradle.properties 和直接 Gradle 调用。
val expectedCache = gradleBuildRoot.dir("GradleCache").asFile.canonicalFile
val defaultCache = androidTemplate.dir(".gradle").asFile.canonicalFile
val activeCache = gradle.startParameter.projectCacheDir?.canonicalFile ?: defaultCache
val defaultStudioFixture = selectedProject == null && panguLinkMode == "Monolithic"
require(activeCache == expectedCache || (activeCache == defaultCache && defaultStudioFixture)) {
    "This Android build requires --project-cache-dir \"$expectedCache\". The active cache is \"$activeCache\"."
}
layout.buildDirectory.set(gradleBuildRoot.dir("app"))
rootProject.layout.buildDirectory.set(gradleBuildRoot.dir("root"))

val forge = engine.dir("Source/ThirdParty/TheForge/Repo")

android {
    namespace = "org.panguengine.presentationcheck"
    ndkVersion = "30.0.16248370"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = projectApplicationId ?: namespace
        manifestPlaceholders["gameLabel"] = selectedProject?.name ?: "Presentation Check"
        manifestPlaceholders["nativeEntry"] = nativeEntry
        manifestPlaceholders["activityName"] = if (presentationProbe)
            "org.panguengine.presentationcheck.PresentationProbeActivity" else "android.app.NativeActivity"
        minSdk = 29
        targetSdk = 29
        versionCode = 1
        versionName = "1.0"
        ndk.abiFilters += "arm64-v8a"
        externalNativeBuild.cmake {
            arguments += listOf("-DANDROID_STL=c++_shared", "-DPANGU_FORGE_USE_PREFAB_SWAPPY=ON", "-DPANGU_LINK_MODE=$panguLinkMode")
            if (selectedProject == null) arguments += listOf(
                "-DBUILD_TESTING=ON",
                "-DPANGU_BUILD_ENGINE_TESTS=ON",
                "-DPANGU_BUILD_FORGE_LINK_CHECK=ON",
                "-DPANGU_BUILD_TRIANGLE_SHADER_CHECK=OFF",
            )
            if (selectedProject != null) {
                // AGP 直接运行生成的 Ninja 命令，必须在构造其原生模型时选择同一生成器入口。
                val launcher = gradleBuildRoot.file("Launcher/PanguProjectBuildLauncher.exe").asFile.invariantSeparatorsPath
                arguments += listOf("-DBUILD_TESTING=OFF", "-DPANGU_TARGET_KIND=Game",
                    "-DPANGU_PROJECT_MANIFEST=${selectedProject.resolve("Project.toml").invariantSeparatorsPath}",
                    "-DPANGU_ENGINE_SOURCE_DIR=${engine.asFile.canonicalFile.invariantSeparatorsPath}",
                    "-DPANGU_ANDROID_PROJECT=${selectedProject.invariantSeparatorsPath}", "-DPANGU_ANDROID_PRESENTATION_PROBE=$presentationProbe",
                    "-DPANGU_ANDROID_GRADLE_LAUNCHER=$launcher", "-DCMAKE_MAKE_PROGRAM=$launcher")
            }
            targets += if (selectedProject == null) "PanguAndroidPresentationCheck" else nativeEntry
        }
    }

    flavorDimensions += "swappy"
    productFlavors {
        create("agdk") {
            dimension = "swappy"
        }
    }

    externalNativeBuild.cmake {
        path = selectedProject?.let { it.resolve("CMakeLists.txt").takeIf(File::isFile)
            ?: engine.file("cmake/ProjectConsumer/CMakeLists.txt").asFile } ?: engine.file("CMakeLists.txt").asFile
        version = "4.1.2"
        buildStagingDirectory = gradleBuildRoot.dir("CMake").asFile
    }
    buildFeatures.prefab = true
    if (presentationProbe) {
        sourceSets.getByName("main").java.srcDir(engine.dir("Tests/Renderer/PresentationCheck/AndroidProbe/java"))
    }
    packaging.jniLibs.useLegacyPackaging = true
}

androidComponents.onVariants { variant ->
    val buildType = checkNotNull(variant.buildType).replaceFirstChar(Char::uppercaseChar)
    variant.outputs.forEach { output ->
        output.outputFileName.set("$apkProjectName-$panguLinkMode-$buildType.apk")
    }
    val nativeShaderRoot = gradleBuildRoot.dir("NativeShaders/${variant.name}")
    if (selectedProject != null) {
        checkNotNull(variant.externalNativeBuild).arguments.add("-DPANGU_ANDROID_ASSET_ROOT:PATH=${nativeShaderRoot.asFile.invariantSeparatorsPath}")
    }
    val stageForgeAssets = tasks.register<StageForgeAssets>(variant.computeTaskName("stage", "ForgeAssets")) {
        // 合并原生库的产物依赖该变体的 CMake 目标，后者同时生成着色器。
        dependsOn(variant.artifacts.get(SingleArtifact.MERGED_NATIVE_LIBS))
        pathStatement.set(androidTemplate.file("PathStatement.txt"))
        gpuData.set(forge.file("Common_3/OS/Android/android_gpu.data"))
        gpuConfig.set(androidTemplate.file("GPUCfg/gpu.cfg"))
        compiledAssetFiles.convention(emptySet())
        inputSources.convention(emptySet())
        if (selectedProject != null) {
            inputSources.set(providers.fileContents(nativeShaderRoot.file("InputSources.txt")).asText.map {
                it.lineSequence().filter(String::isNotEmpty).toSet()
            })
            projectAssets.from(selectedProject.resolve("Assets"))
            projectConfig.from(selectedProject.resolve("Config"))
            compiledShaders.set(layout.dir(providers.fileContents(nativeShaderRoot.file("ShaderRoot.txt")).asText.map { file(it) }))
            compiledAssets.set(layout.dir(providers.fileContents(nativeShaderRoot.file("AssetRoot.txt")).asText.map { file(it) }))
            compiledAssetFiles.set(providers.fileContents(nativeShaderRoot.file("AssetFiles.txt")).asText.map {
                it.lineSequence().filter(String::isNotEmpty).toSet()
            })
        }
        outputDirectory.set(layout.buildDirectory.dir("generated/forgeAssets/${variant.name}"))
    }
    variant.sources.assets?.addGeneratedSourceDirectory(stageForgeAssets, StageForgeAssets::outputDirectory)
    if (selectedProject != null) {
        // 仅改变大小写时 Gradle 的文件增量可能仍引用旧 NTFS 目录项。逻辑名集合变化
        // 作为普通输入，要求 AGP 重新生成本变体的合并、压缩和打包索引。
        val assetConsumers = setOf(
            variant.computeTaskName("merge", "Assets"),
            variant.computeTaskName("compress", "Assets"),
            "package${variant.name.replaceFirstChar(Char::uppercaseChar)}",
        )
        tasks.matching { it.name in assetConsumers }.configureEach {
            inputs.property("panguCompiledAssetFiles", stageForgeAssets.flatMap { it.compiledAssetFiles })
            inputs.property("panguInputSourceFiles", stageForgeAssets.flatMap { it.inputSources })
        }
    }
}

dependencies {
    val swappyAar = providers.gradleProperty("panguSwappyAar").orNull
    add("agdkImplementation", if (swappyAar == null) "androidx.games:games-frame-pacing:2.1.3" else files(swappyAar))
}
