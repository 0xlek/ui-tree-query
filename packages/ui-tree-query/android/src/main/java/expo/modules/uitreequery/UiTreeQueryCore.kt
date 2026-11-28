package expo.modules.uitreequery

object UiTreeQueryCore {
  init {
    System.loadLibrary("uitreequery")
  }

  private external fun build(cmd: ByteArray, params: ByteArray, native: ByteArray, react: ByteArray, error: ByteArray): ByteArray?

  fun build(cmd: String, params: String, native: String, react: String?, error: String?): String? =
    build(cmd.utf8(), params.utf8(), native.utf8(), (react ?: "null").utf8(), (error ?: "").utf8())?.toString(Charsets.UTF_8)

  external fun fpsFrame(vsyncSeconds: Double, nowEpochMs: Double)
  external fun fpsSetRefreshRate(hz: Double)
  external fun fpsCurrent(): Double
  external fun fpsNeedsFrames(): Boolean
  external fun fpsPurge(nowEpochMs: Double): Int
  external fun fpsPause()
  external fun fpsReset()
  private external fun fpsCommand(params: ByteArray, nowEpochMs: Double): ByteArray?

  fun fpsCommand(params: String, nowEpochMs: Double): String =
    fpsCommand(params.utf8(), nowEpochMs)?.toString(Charsets.UTF_8) ?: "{}"

  private fun String.utf8() = toByteArray(Charsets.UTF_8)
}
