import com.android.build.api.artifact.SingleArtifact
import com.android.build.api.artifact.impl.ArtifactsImpl
import com.android.build.api.variant.BuiltArtifactsLoader
import com.android.build.gradle.internal.scope.InternalArtifactType
import com.android.build.gradle.internal.scope.InternalMultipleArtifactType
import groovy.json.JsonOutput
import groovy.json.JsonSlurper
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.util.Locale
import java.util.UUID
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import javax.inject.Inject
import org.gradle.process.ExecOperations

plugins {
    id("com.android.application") version "9.4.1"
}

data class BundleMember(val path: String, val size: Long, val sha256: String, val native: Boolean)

class StageHandoff(file: File) {
    private val metadata = AndroidStageIO.readObject(file)
    val batch = (metadata["batch"] as String).also {
        require(it.matches(Regex("[0-9a-f]{32}"))) { "Invalid Android Stage batch ID" }
    }
    val tool = File(metadata["tool"] as String)
    val request = File(metadata["request"] as String)
    val receipt = File(metadata["receipt"] as String)
    val descriptor = File(AndroidStageIO.readObject(receipt)["manifestPath"] as String)
    private val manifest = AndroidStageIO.readObject(descriptor)
    private val payload = File(manifest["payload"] as String)
    val members = (manifest["members"] as List<*>).map { value ->
        val row = value as Map<*, *>
        BundleMember(row["path"] as String, (row["size"] as Number).toLong(),
            row["sha256"] as String, row["native"] as Boolean)
    }
    val inputs = listOf(tool, request, receipt, descriptor) + members.map { payload.resolve(it.path) }

    fun verify(exec: ExecOperations, operation: String, root: File) {
        exec.exec {
            commandLine(tool, "verify-stage", "--receipt", receipt, "--batch", batch, "--request", request,
                operation, root.canonicalFile)
        }
    }
}

abstract class ProduceAssetStage : DefaultTask() {
    @get:InputFile
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val policy: RegularFileProperty

    @get:InputFile
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val graph: RegularFileProperty

    @get:InputFile
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val nativeConfig: RegularFileProperty

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val forgeFiles: ConfigurableFileCollection

    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val nativeLibraries: DirectoryProperty

    @get:OutputFile
    abstract val handoff: RegularFileProperty

    @get:Inject
    abstract val exec: ExecOperations

    init {
        // 策略的挂载可横跨外部目录。每轮在 Cook 锁内重读，禁止使用 Gradle 的旧批次输出。
        outputs.upToDateWhen { false }
        outputs.doNotCacheIf("Stage must validate the current Cook inputs") { true }
    }

    @TaskAction
    fun produce() {
        val handoffFile = handoff.get().asFile
        Files.deleteIfExists(handoffFile.toPath())
        val config = AndroidStageIO.readObject(nativeConfig.get().asFile)
        val shaderRoot = File(config["shaderRoot"] as String)
        val support = mutableListOf<Map<String, String>>()
        fun add(file: File, path: String, role: String) {
            require(file.isFile) { "Missing Stage support file: $file" }
            val source = file.toPath().toRealPath().toFile().invariantSeparatorsPath
            support += mapOf("source" to source, "path" to path, "role" to role)
        }
        for (file in forgeFiles.files) {
            when (file.name) {
                "PathStatement.txt" -> add(file, file.name, "pathStatement")
                "android_gpu.data" -> add(file, "GPUCfg/gpu.data", "gpuConfig")
                "gpu.cfg" -> add(file, "GPUCfg/gpu.cfg", "gpuConfig")
                else -> error("Unknown Forge support file: $file")
            }
        }
        for (value in config["shaders"] as List<*>) {
            val shader = value as String
            add(shaderRoot.resolve(shader), "CompiledShaders/$shader", "shader")
        }
        val libraries = nativeLibraries.get().asFile
        for (file in libraries.walkTopDown().filter(File::isFile).sortedBy(File::getName)) {
            val path = file.relativeTo(libraries).invariantSeparatorsPath
            require(path.matches(Regex("lib/arm64-v8a/lib[^/]+[.]so"))) { "Unexpected JNI member: $path" }
            val role = when {
                file.name == "libPanguPackagedGame.so" -> "binary"
                file.name.startsWith("libPanguGame-") -> "module"
                else -> "supportLibrary"
            }
            add(file, path, role)
        }
        require(support.any { it["role"] == "binary" }) { "Missing ARM64 Game entry library" }

        val batch = UUID.randomUUID().toString().replace("-", "")
        val rounds = handoffFile.parentFile.resolve("Rounds")
        Files.createDirectories(rounds.toPath())
        val run = Files.createDirectory(rounds.resolve(batch).toPath()).toFile()
        val request = run.resolve("request.json")
        val receipt = run.resolve("receipt.json")
        request.writeText(JsonOutput.toJson(mapOf("version" to 1,
            "policy" to policy.get().asFile.invariantSeparatorsPath,
            "buildGraph" to (AndroidStageIO.readObject(graph.get().asFile) + ("supportFiles" to support)))))
        val tool = File(config["tool"] as String)
        receipt.outputStream().use { output ->
            exec.exec {
                commandLine(tool, "stage-assets", "--request", request, "--batch", batch)
                standardOutput = output
            }
        }
        val stage = AndroidStageIO.readObject(receipt)
        require(stage["batch"] == batch && stage["projectId"] == config["projectId"] &&
            stage["targetId"] == config["targetId"]) { "Stage receipt does not match this Android build" }
        handoffFile.writeText(JsonOutput.toJson(mapOf("batch" to batch, "tool" to tool.invariantSeparatorsPath,
            "request" to request.invariantSeparatorsPath, "receipt" to receipt.invariantSeparatorsPath)))
    }
}

abstract class StageForgeAssets : DefaultTask() {
    @get:Optional
    @get:InputFile
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val handoff: RegularFileProperty

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val bundleInputs: ConfigurableFileCollection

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

    @get:Inject
    abstract val exec: ExecOperations

    @TaskAction
    fun stage() {
        // 同一 NTFS 目录项可有不同大小写拼写。变体的生成目录只在任务失效时重建，
        // 避免 Sync 清除旧拼写时同时移除刚写入的新目录项。
        files.delete { delete(outputDirectory) }
        if (handoff.isPresent) {
            val output = outputDirectory.get().asFile
            Files.createDirectories(output.parentFile.toPath())
            StageHandoff(handoff.get().asFile).verify(exec, "--materialize-bundle", output)
            return
        }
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

object AndroidStageIO {
    fun readObject(file: File): Map<*, *> = JsonSlurper().parse(file, "UTF-8") as Map<*, *>

    fun archiveMembers(archive: ZipFile): Map<String, ZipEntry> {
        val entries = linkedMapOf<String, ZipEntry>()
        val folded = mutableMapOf<String, String>()
        val directories = mutableSetOf<String>()
        val parents = mutableSetOf<String>()
        for (entry in archive.entries()) {
            val name = entry.name
            val parts = name.removeSuffix("/").split('/')
            require(parts.all { part ->
                part.isNotEmpty() && part != "." && part != ".." && !part.endsWith('.') && !part.endsWith(' ') &&
                    part.none { it.code < 32 || it in "\\:<>|\"?*" }
            }) { "Unsafe APK member: $name" }
            var path = ""
            for ((index, part) in parts.withIndex()) {
                path += if (index == 0) part else "/$part"
                val prior = folded.putIfAbsent(path.lowercase(Locale.ROOT), path)
                require(prior == null || prior == path) { "Conflicting APK member spelling: $name" }
                if (index < parts.lastIndex) {
                    require(path !in entries) { "APK member is also a directory: $path" }
                    parents.add(path)
                }
            }
            if (entry.isDirectory) {
                require(directories.add(path) && path !in entries) { "Duplicate APK member: $name" }
            } else {
                require(path !in directories && path !in parents && entries.putIfAbsent(path, entry) == null) {
                    "Duplicate APK member: $name"
                }
            }
        }
        require(parents.containsAll(directories)) { "Unexpected APK directory" }
        return entries
    }

    data class ApkContent(val size: Long, val sha256: String)

    fun fingerprint(stream: InputStream, limit: Long = Long.MAX_VALUE): ApkContent {
        val digest = MessageDigest.getInstance("SHA-256")
        var length = 0L
        val buffer = ByteArray(64 * 1024)
        while (true) {
            val count = stream.read(buffer)
            if (count < 0) break
            length += count
            require(length <= limit) { "Expanded APK member exceeds declared size" }
            digest.update(buffer, 0, count)
        }
        return ApkContent(length, digest.digest().toHexString())
    }
}

abstract class VerifyAssetStageApk : DefaultTask() {
    @get:InputFile
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val handoff: RegularFileProperty

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.ABSOLUTE)
    abstract val bundleInputs: ConfigurableFileCollection

    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val apkDirectory: DirectoryProperty

    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val linkedResources: DirectoryProperty

    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val javaResources: RegularFileProperty

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val dexSources: ConfigurableFileCollection

    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val appMetadata: RegularFileProperty

    @get:Optional
    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val apkSigner: RegularFileProperty

    @get:Internal
    abstract val apkLoader: Property<BuiltArtifactsLoader>

    @get:OutputFile
    abstract val verified: RegularFileProperty

    @get:Inject
    abstract val exec: ExecOperations

    @TaskAction
    fun verify() {
        val stage = StageHandoff(handoff.get().asFile)
        val apkBuild = checkNotNull(apkLoader.get().load(apkDirectory.get()))
        val apk = File(apkBuild.elements.single().outputFile)
        val latest = verified.get().asFile
        val delivered = latest.parentFile.resolve(stage.batch).resolve(apk.name)
        Files.createDirectories(delivered.parentFile.toPath())
        val pending = Files.createTempFile(delivered.parentFile.toPath(), "apk-", ".pending")
        try {
            // 验包和发布使用同一份字节。失败后，上一份通过验证的 APK 和入口保持可读。
            Files.copy(apk.toPath(), pending, StandardCopyOption.REPLACE_EXISTING)
            val extracted = Files.createTempDirectory(temporaryDir.toPath(), "assets-").toFile()
            try {
                checkApk(pending.toFile(), stage, extracted)
                stage.verify(exec, "--check-bundle", extracted)
                if (apkSigner.isPresent) {
                    val java = File(System.getProperty("java.home"), "bin/java")
                    exec.exec { commandLine(java, "-jar", apkSigner.get().asFile, "verify", pending.toFile()) }
                }
            } finally {
                extracted.deleteRecursively()
            }
            Files.move(pending, delivered.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
            val digest = delivered.inputStream().use { AndroidStageIO.fingerprint(it).sha256 }
            val publication = Files.createTempFile(latest.parentFile.toPath(), "verified-", ".tmp")
            try {
                publication.toFile().writeText(JsonOutput.toJson(mapOf(
                    "batch" to stage.batch, "receipt" to stage.receipt.invariantSeparatorsPath,
                    "request" to stage.request.invariantSeparatorsPath, "tool" to stage.tool.invariantSeparatorsPath,
                    "apk" to delivered.invariantSeparatorsPath, "apkSha256" to digest,
                    "applicationId" to apkBuild.applicationId)))
                Files.move(publication, latest.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
            } finally {
                Files.deleteIfExists(publication)
            }
        } finally {
            Files.deleteIfExists(pending)
        }
        logger.lifecycle("Android asset stage verified: $delivered")
    }

    private fun checkApk(apk: File, stage: StageHandoff, extracted: File) {
        val platform = mutableMapOf<String, AndroidStageIO.ApkContent>()
        val resource = linkedResources.get().asFile.listFiles { it.extension == "ap_" }!!.single()
        for (source in listOf(resource, javaResources.get().asFile)) {
            ZipFile(source).use { archive ->
                for ((name, entry) in AndroidStageIO.archiveMembers(archive)) {
                    require(platform.putIfAbsent(name, archive.getInputStream(entry).use { AndroidStageIO.fingerprint(it) }) == null) {
                        "Duplicate Android platform input: $name"
                    }
                }
            }
        }
        val metadata = appMetadata.get().asFile.inputStream().use { AndroidStageIO.fingerprint(it) }
        platform["META-INF/com/android/build/gradle/app-metadata.properties"] = metadata
        val dex = dexSources.files.flatMap { source ->
            source.walkTopDown().filter { it.isFile && it.extension == "dex" }.toList()
        }.map { file -> file.inputStream().use { AndroidStageIO.fingerprint(it) } }.groupingBy { it }.eachCount()

        ZipFile(apk).use { archive ->
            val entries = AndroidStageIO.archiveMembers(archive).toMutableMap()
            val expectedAssets = stage.members.filterNot(BundleMember::native).mapTo(mutableSetOf()) { "assets/${it.path}" }
            val actualAssets = entries.keys.filterTo(mutableSetOf()) { it.startsWith("assets/") }
            val undeclared = actualAssets - expectedAssets
            val missing = expectedAssets - actualAssets
            require(undeclared.isEmpty() && missing.isEmpty()) {
                "APK asset members differ from the Stage manifest: undeclared=$undeclared, missing=$missing"
            }
            for ((name, expected) in platform) {
                val entry = requireNotNull(entries.remove(name)) { "Missing Android platform member: $name" }
                require(archive.getInputStream(entry).use { AndroidStageIO.fingerprint(it, expected.size) } == expected) {
                    "Wrong platform member: $name"
                }
            }
            val packagedDex = (1..dex.values.sum()).map { index ->
                val name = if (index == 1) "classes.dex" else "classes$index.dex"
                val entry = requireNotNull(entries.remove(name)) { "Missing Android DEX member: $name" }
                require(dex.keys.any { it.size == entry.size }) { "Wrong Android DEX member length: $name" }
                archive.getInputStream(entry).use { AndroidStageIO.fingerprint(it, entry.size) }
            }.groupingBy { it }.eachCount()
            require(packagedDex == dex) { "Android DEX payload differs from the current variant" }
            for (member in stage.members) {
                val path = if (member.native) member.path else "assets/${member.path}"
                val entry = requireNotNull(entries.remove(path)) { "Missing APK member: $path" }
                require(entry.size == member.size) { "Wrong APK member length: $path" }
                if (member.native) {
                    require(archive.getInputStream(entry).use { AndroidStageIO.fingerprint(it, member.size) }
                        == AndroidStageIO.ApkContent(member.size, member.sha256)) {
                        "Wrong APK native library: $path"
                    }
                } else {
                    val target = extracted.resolve(member.path).toPath()
                    Files.createDirectories(target.parent)
                    archive.getInputStream(entry).use { input ->
                        Files.newOutputStream(target).use { output ->
                            val buffer = ByteArray(64 * 1024)
                            var remaining = member.size
                            while (remaining > 0) {
                                val count = input.read(buffer, 0, minOf(remaining, buffer.size.toLong()).toInt())
                                require(count > 0) { "Truncated APK member: $path" }
                                output.write(buffer, 0, count)
                                remaining -= count
                            }
                            require(input.read() == -1) { "Expanded APK member exceeds declared size: $path" }
                        }
                    }
                }
            }
            require(entries.isEmpty()) { "Undeclared APK members: ${entries.keys}" }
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
val panguAssetStageRequest = providers.gradleProperty("panguAssetStageRequest").orNull?.let {
    val request = File(it)
    require(selectedProject != null && request.isAbsolute && request.isFile) {
        "panguAssetStageRequest requires panguProject and an absolute path to a Stage policy"
    }
    request.canonicalFile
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
        checkNotNull(variant.externalNativeBuild).arguments.add(
            "-DPANGU_ASSET_STAGE_REQUEST:FILEPATH=${panguAssetStageRequest?.invariantSeparatorsPath.orEmpty()}")
    }
    val producer = panguAssetStageRequest?.let { policy ->
        val artifacts = variant.artifacts as ArtifactsImpl
        tasks.register<ProduceAssetStage>(variant.computeTaskName("produce", "AssetStage")) {
            dependsOn(variant.artifacts.get(SingleArtifact.MERGED_NATIVE_LIBS))
            this.policy.fileValue(policy)
            graph.set(nativeShaderRoot.file("Graph.json"))
            nativeConfig.set(nativeShaderRoot.file("Android.json"))
            forgeFiles.from(androidTemplate.file("PathStatement.txt"),
                forge.file("Common_3/OS/Android/android_gpu.data"), androidTemplate.file("GPUCfg/gpu.cfg"))
            nativeLibraries.set(artifacts.get(InternalArtifactType.STRIPPED_NATIVE_LIBS))
            handoff.set(nativeShaderRoot.file("CurrentBatch.json"))
        }
    }
    val handoffFile = producer?.flatMap { it.handoff }
    val bundleInputs = handoffFile?.map { StageHandoff(it.asFile).inputs }
    val bundleFingerprint = handoffFile?.map { file ->
        StageHandoff(file.asFile).members.filterNot(BundleMember::native).map { "${it.path} ${it.size} ${it.sha256}" }
    }
    val stageForgeAssets = tasks.register<StageForgeAssets>(variant.computeTaskName("stage", "ForgeAssets")) {
        // 合并原生库的产物依赖该变体的 CMake 目标，后者同时生成着色器。
        dependsOn(variant.artifacts.get(SingleArtifact.MERGED_NATIVE_LIBS))
        pathStatement.set(androidTemplate.file("PathStatement.txt"))
        gpuData.set(forge.file("Common_3/OS/Android/android_gpu.data"))
        gpuConfig.set(androidTemplate.file("GPUCfg/gpu.cfg"))
        compiledAssetFiles.convention(emptySet())
        inputSources.convention(emptySet())
        if (handoffFile != null) {
            handoff.set(handoffFile)
            this.bundleInputs.from(bundleInputs)
        } else if (selectedProject != null) {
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
            if (bundleFingerprint != null) {
                inputs.property("panguAssetStageFiles", bundleFingerprint)
            } else {
                inputs.property("panguCompiledAssetFiles", stageForgeAssets.flatMap { it.compiledAssetFiles })
                inputs.property("panguInputSourceFiles", stageForgeAssets.flatMap { it.inputSources })
            }
        }
    }
    if (handoffFile != null) {
        val artifacts = variant.artifacts as ArtifactsImpl
        val buildTools = android.buildToolsVersion
        val verify = tasks.register<VerifyAssetStageApk>(variant.computeTaskName("verify", "AssetStageApk")) {
            handoff.set(handoffFile)
            this.bundleInputs.from(bundleInputs)
            apkDirectory.set(variant.artifacts.get(SingleArtifact.APK))
            apkLoader.set(variant.artifacts.getBuiltArtifactsLoader())
            linkedResources.set(artifacts.get(InternalArtifactType.LINKED_RESOURCES_BINARY_FORMAT))
            javaResources.set(artifacts.get(InternalArtifactType.MERGED_JAVA_RES))
            dexSources.from(artifacts.getAll(InternalMultipleArtifactType.DEX),
                artifacts.get(InternalArtifactType.DESUGAR_LIB_DEX).map { listOf(it.asFile) }.orElse(emptyList()),
                artifacts.get(InternalArtifactType.GLOBAL_SYNTHETICS_DEX).map { listOf(it.asFile) }.orElse(emptyList()))
            appMetadata.set(artifacts.get(InternalArtifactType.APP_METADATA))
            if (variant.debuggable) {
                apkSigner.set(androidComponents.sdkComponents.sdkDirectory.map {
                    it.file("build-tools/$buildTools/lib/apksigner.jar")
                })
            }
            verified.set(gradleBuildRoot.file("Verified/${variant.name}/LatestReceipt.json"))
        }
        val assemble = "assemble${variant.name.replaceFirstChar(Char::uppercaseChar)}"
        tasks.matching { it.name == assemble }.configureEach { dependsOn(verify) }
    }
}

dependencies {
    val swappyAar = providers.gradleProperty("panguSwappyAar").orNull
    add("agdkImplementation", if (swappyAar == null) "androidx.games:games-frame-pacing:2.1.3" else files(swappyAar))
}
