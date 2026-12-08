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

    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val compiledShaders: DirectoryProperty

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
        files.sync {
            into(outputDirectory)
            from(pathStatement)
            into("GPUCfg") {
                from(gpuData) { rename { "gpu.data" } }
                from(gpuConfig)
            }
            into("CompiledShaders") {
                from(compiledShaders)
            }
            into("Assets") { from(projectAssets) }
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
val apkProjectName = projectName?.let { name ->
    name.split('-', '_').joinToString("") { it.replaceFirstChar(Char::uppercaseChar) }.ifEmpty { name }
}
val indexedMesh = providers.gradleProperty("panguIndexedMesh").orElse("false").get().toBooleanStrict()
val meshTransform = providers.gradleProperty("panguMeshTransform").orElse("false").get().toBooleanStrict()
require(!(meshTransform && indexedMesh)) { "Choose one indexed mesh fixture" }
require(selectedProject == null || !(meshTransform || indexedMesh)) { "Project scenes are selected by the scene Intent extra" }
val modeBuildRoot = if (selectedProject == null) engine.dir("Build/Android/Tests/NativeActivity/Gradle/$panguLinkMode")
    else layout.projectDirectory.dir(selectedProject.resolve("Build/Android/Gradle/$panguLinkMode").absolutePath)
val gradleBuildRoot = when {
    meshTransform -> modeBuildRoot.dir("MeshTransform")
    indexedMesh -> modeBuildRoot.dir("IndexedMesh")
    else -> modeBuildRoot
}
// Gradle 在读取构建脚本前打开任务历史。校验它的真实位置也覆盖 IDE、gradle.properties 和直接 Gradle 调用。
val expectedCache = gradleBuildRoot.dir("GradleCache").asFile.canonicalFile
val defaultCache = androidTemplate.dir(".gradle").asFile.canonicalFile
val activeCache = gradle.startParameter.projectCacheDir?.canonicalFile ?: defaultCache
val defaultStudioFixture = selectedProject == null && panguLinkMode == "Monolithic" && !indexedMesh && !meshTransform
require(activeCache == expectedCache || (activeCache == defaultCache && defaultStudioFixture)) {
    "This Android build requires --project-cache-dir \"$expectedCache\". The active cache is \"$activeCache\"."
}
layout.buildDirectory.set(gradleBuildRoot.dir("app"))
rootProject.layout.buildDirectory.set(gradleBuildRoot.dir("root"))

val forge = engine.dir("Source/ThirdParty/TheForge/Repo")

android {
    namespace = "com.pangulabs.nativeactivitycheck.gradle"
    ndkVersion = "30.0.16248370"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = projectApplicationId ?: namespace
        manifestPlaceholders["gameLabel"] = selectedProject?.name ?: "Pangu NativeActivity Check"
        manifestPlaceholders["nativeEntry"] = if (selectedProject == null) "PanguNativeActivityCheck" else "PanguPackagedGame"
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
                "-DPANGU_BUILD_NATIVE_ACTIVITY_TRIANGLE=ON",
                "-DPANGU_BUILD_NATIVE_ACTIVITY_INDEXED_MESH=${if (indexedMesh) "ON" else "OFF"}",
                "-DPANGU_BUILD_NATIVE_ACTIVITY_MESH_TRANSFORM=${if (meshTransform) "ON" else "OFF"}",
                "-DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON",
            )
            if (selectedProject != null) {
                // AGP 直接运行生成的 Ninja 命令，必须在构造其原生模型时选择同一生成器入口。
                val launcher = gradleBuildRoot.file("Launcher/PanguProjectBuildLauncher.exe").asFile.invariantSeparatorsPath
                arguments += listOf("-DBUILD_TESTING=OFF", "-DPANGU_TARGET_KIND=Game",
                    "-DPANGU_PROJECT_MANIFEST=${selectedProject.resolve("Project.toml").invariantSeparatorsPath}",
                    "-DPANGU_ENGINE_SOURCE_DIR=${engine.asFile.canonicalFile.invariantSeparatorsPath}",
                    "-DPANGU_ANDROID_PROJECT=${selectedProject.invariantSeparatorsPath}",
                    "-DPANGU_ANDROID_GRADLE_LAUNCHER=$launcher", "-DCMAKE_MAKE_PROGRAM=$launcher")
            }
            targets += if (selectedProject == null) "PanguNativeActivityCheck" else "PanguPackagedGame"
        }
    }

    flavorDimensions += "swappy"
    productFlavors {
        create("agdk") {
            dimension = "swappy"
            if (selectedProject == null) applicationIdSuffix = ".agdk"
        }
    }

    externalNativeBuild.cmake {
        path = selectedProject?.let { it.resolve("CMakeLists.txt").takeIf(File::isFile)
            ?: engine.file("cmake/ProjectConsumer/CMakeLists.txt").asFile } ?: engine.file("CMakeLists.txt").asFile
        version = "4.1.2"
        buildStagingDirectory = gradleBuildRoot.dir("CMake").asFile
    }
    buildFeatures.prefab = true
    packaging.jniLibs.useLegacyPackaging = true
}

androidComponents.onVariants { variant ->
    if (apkProjectName != null) {
        val buildType = checkNotNull(variant.buildType).replaceFirstChar(Char::uppercaseChar)
        variant.outputs.forEach { output ->
            output.outputFileName.set("$apkProjectName-$panguLinkMode-$buildType.apk")
        }
    }
    val nativeShaderRoot = gradleBuildRoot.dir("NativeShaders/${variant.name}")
    checkNotNull(variant.externalNativeBuild).arguments.add(
        "-D${if (selectedProject == null) "PANGU_NATIVE_ACTIVITY_SHADER_OUTPUT_ROOT" else "PANGU_ANDROID_ASSET_ROOT"}:PATH=${nativeShaderRoot.asFile.invariantSeparatorsPath}",
    )
    val stageForgeAssets = tasks.register<StageForgeAssets>(variant.computeTaskName("stage", "ForgeAssets")) {
        // 合并原生库的产物依赖该变体的 CMake 目标，后者同时生成着色器。
        dependsOn(variant.artifacts.get(SingleArtifact.MERGED_NATIVE_LIBS))
        pathStatement.set(androidTemplate.file("PathStatement.txt"))
        gpuData.set(forge.file("Common_3/OS/Android/android_gpu.data"))
        gpuConfig.set(androidTemplate.file("GPUCfg/gpu.cfg"))
        if (selectedProject == null) {
            compiledShaders.set(nativeShaderRoot.dir("CompiledShaders"))
        } else {
            projectAssets.from(selectedProject.resolve("Assets"))
            projectConfig.from(selectedProject.resolve("Config"))
            compiledShaders.set(layout.dir(providers.fileContents(nativeShaderRoot.file("ShaderRoot.txt")).asText.map { file(it) }))
        }
        outputDirectory.set(layout.buildDirectory.dir("generated/forgeAssets/${variant.name}"))
    }
    variant.sources.assets?.addGeneratedSourceDirectory(stageForgeAssets, StageForgeAssets::outputDirectory)
}

dependencies {
    val swappyAar = providers.gradleProperty("panguSwappyAar").orNull
    add("agdkImplementation", if (swappyAar == null) "androidx.games:games-frame-pacing:2.1.3" else files(swappyAar))
}
