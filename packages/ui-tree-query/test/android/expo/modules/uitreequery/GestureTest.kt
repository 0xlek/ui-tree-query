package expo.modules.uitreequery

import android.content.Context
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.VelocityTracker
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

/**
 * Android's own recognizers read the player's MotionEvents as a finger's: GestureDetector sees a
 * double tap, ScaleGestureDetector the pinch's scale, VelocityTracker a fling, and no velocity when
 * the finger stops before lifting.
 */
@RunWith(AndroidJUnit4::class)
class GestureTest {
  private val context: Context = InstrumentationRegistry.getInstrumentation().targetContext
  private fun frames(until: Double) = generateSequence(0.0) { it + 16.67 }.takeWhile { it <= until + 16.67 }.toList().toDoubleArray()

  private fun onMain(block: () -> Unit) = InstrumentationRegistry.getInstrumentation().runOnMainSync(block)

  @Test
  fun doubleTapIsRecognized() = onMain {
    var doubles = 0
    val detector = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
      override fun onDown(e: MotionEvent) = true
      override fun onDoubleTap(e: MotionEvent): Boolean { doubles++; return true }
    })
    val spec = """{"strokes":[{"points":[{"t":0,"x":200,"y":400},{"t":60,"x":200,"y":400}]},{"points":[{"t":180,"x":202,"y":401},{"t":240,"x":202,"y":401}]}]}"""
    val events = GesturePlayer.eventsForTesting(spec, frames(260.0))
    events.forEach { detector.onTouchEvent(it); it.recycle() }
    assertEquals(1, doubles)
  }

  @Test
  fun pinchScalesByTheSpread() = onMain {
    var scale = 1f
    var beginSpan = 0f
    var lastSpan = 0f
    val detector = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
      override fun onScaleBegin(d: ScaleGestureDetector): Boolean { beginSpan = d.currentSpan; return true }
      override fun onScale(d: ScaleGestureDetector): Boolean { scale *= d.scaleFactor; lastSpan = d.currentSpan; return true }
    })
    // 500 px apart spreading to 1500: three times. Android ignores fingers closer than its minimum
    // scaling span (config_minScalingSpan, about 27 mm), so a real pinch starts wider than that.
    val spec = """{"strokes":[{"points":[{"t":0,"x":450,"y":800},{"t":300,"x":-50,"y":800}]},{"points":[{"t":0,"x":950,"y":800},{"t":300,"x":1450,"y":800}]}]}"""
    val events = GesturePlayer.eventsForTesting(spec, frames(320.0))
    assertTrue(events.any { it.pointerCount == 2 && it.actionMasked == MotionEvent.ACTION_POINTER_DOWN })
    events.forEach { detector.onTouchEvent(it); it.recycle() }
    // The detector measures from where it started scaling (once past its threshold) to the end.
    assertEquals(1500f, lastSpan, 15f)
    assertEquals(1500f / beginSpan, scale, 0.05f)
  }

  @Test
  fun flingHasVelocityAndAHeldReleaseDoesNot() = onMain {
    fun velocityAtRelease(spec: String, until: Double): Float {
      val tracker = VelocityTracker.obtain()
      val events = GesturePlayer.eventsForTesting(spec, frames(until))
      var v = 0f
      for (e in events) {
        tracker.addMovement(e)
        if (e.actionMasked == MotionEvent.ACTION_UP) {
          tracker.computeCurrentVelocity(1000)
          v = tracker.yVelocity
        }
        e.recycle()
      }
      tracker.recycle()
      return v
    }
    // 300 px up in 150 ms: about -2000 px/s at release.
    val fling = velocityAtRelease("""{"strokes":[{"points":[{"t":0,"x":200,"y":900},{"t":150,"x":200,"y":600}]}]}""", 170.0)
    assertTrue("fling velocity $fling", fling < -1500)
    val held = velocityAtRelease("""{"strokes":[{"points":[{"t":0,"x":200,"y":900},{"t":150,"x":200,"y":600},{"t":300,"x":200,"y":600}]}]}""", 320.0)
    assertTrue("held velocity $held", kotlin.math.abs(held) < 50)
  }
}
