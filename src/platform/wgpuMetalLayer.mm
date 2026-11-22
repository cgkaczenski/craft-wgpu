// macOS only (added to the build by CMakeLists.txt on APPLE).

#include "wgpuWindow.h"

#if defined(__APPLE__)

#define GLFW_EXPOSE_NATIVE_COCOA // GLFW_INCLUDE_NONE comes from CMake
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

namespace wgpuWindow
{

// A CAMetalLayer with no colorspace (the default) shows its pixels in the
// display's own colorspace. On a P3 display that oversaturates colors that
// were authored as sRGB. Pinning the layer to sRGB makes macOS convert them,
// which is what the OpenGL path got for free.
void pinMetalLayerToSRGB(GLFWwindow *window)
{
	NSWindow *nsWindow = glfwGetCocoaWindow(window);
	if (!nsWindow) { return; }

	CALayer *layer = nsWindow.contentView.layer;
	if (![layer isKindOfClass:[CAMetalLayer class]]) { return; }

	CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	((CAMetalLayer *)layer).colorspace = srgb;
	CGColorSpaceRelease(srgb);
}

// The menu bar and the Dock are windows of their own above every app's,
// so a borderless window the screen's size sits under them. Presentation
// options hide them for as long as this app is active; macOS shows them
// again while another app is (and hides them when this one comes back).
// The menu bar can only be hidden with the Dock.
void hideMenuBarAndDock(GLFWwindow *window, bool hide)
{
	NSApplicationPresentationOptions options = NSApplicationPresentationDefault;
	if (hide) { options = NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar; }
	@try
	{
		[NSApp setPresentationOptions:options];
	}
	@catch (NSException *e)
	{
		NSLog(@"setPresentationOptions failed: %@", e.reason);
	}

	// What macOS says it did, in the log a second later (the main queue
	// runs while GLFW polls events): the window over the whole screen, the
	// menu bar not shown.
	NSWindow *nsWindow = glfwGetCocoaWindow(window);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		const NSRect frame = nsWindow ? nsWindow.frame : NSZeroRect;
		const NSRect screen = (nsWindow && nsWindow.screen) ? nsWindow.screen.frame : NSZeroRect;
		printf("macOS: menu bar %s, Dock %s, the app %s; window (%g, %g) %gx%g on a screen (%g, %g) %gx%g\n",
			[NSMenu menuBarVisible] ? "shown" : "hidden",
			(NSApp.currentSystemPresentationOptions & NSApplicationPresentationHideDock) ? "hidden" : "shown",
			NSApp.isActive ? "active" : "not active",
			frame.origin.x, frame.origin.y, frame.size.width, frame.size.height,
			screen.origin.x, screen.origin.y, screen.size.width, screen.size.height);
		fflush(stdout);
	});
}

}

#endif
