// SPDX-License-Identifier: BSD-2-Clause
// Apple's frameworks on top of the libxpc under test: preferences (cfprefsd), NSXPCConnection, notifications.
#import <Foundation/Foundation.h>

@protocol Echo
- (void)echo:(NSString *)s numbers:(NSArray *)a reply:(void (^)(NSString *, NSArray *))reply;
@end
@interface Server : NSObject <Echo, NSXPCListenerDelegate>
@end
@implementation Server
- (void)echo:(NSString *)s numbers:(NSArray *)a reply:(void (^)(NSString *, NSArray *))reply { reply([s uppercaseString], a); }
- (BOOL)listener:(NSXPCListener *)l shouldAcceptNewConnection:(NSXPCConnection *)c
{
	c.exportedInterface = [NSXPCInterface interfaceWithProtocol:@protocol(Echo)];
	c.exportedObject = self;
	[c resume];
	return YES;
}
@end

int main(void)
{
	@autoreleasepool {
		setvbuf(stdout, NULL, _IOLBF, 0);
		NSUserDefaults *d = [[NSUserDefaults alloc] initWithSuiteName:@"org.pearos.xpc-test"];
		[d setObject:@"pear" forKey:@"k"];
		[d synchronize];
		printf("defaults: %s\n", [[d stringForKey:@"k"] UTF8String]);
		CFPreferencesSetAppValue(CFSTR("n"), (__bridge CFNumberRef)@42, CFSTR("org.pearos.xpc-test"));
		CFPreferencesAppSynchronize(CFSTR("org.pearos.xpc-test"));
		printf("CFPreferences: %ld\n", (long)CFPreferencesGetAppIntegerValue(CFSTR("n"), CFSTR("org.pearos.xpc-test"), NULL));
		[d removeObjectForKey:@"k"];
		[d synchronize];
		printf("removed: %s\n", [d stringForKey:@"k"] ? "no" : "yes");

		Server *server = [Server new];
		NSXPCListener *l = [NSXPCListener anonymousListener];
		l.delegate = server;
		[l resume];
		NSXPCConnection *c = [[NSXPCConnection alloc] initWithListenerEndpoint:l.endpoint];
		c.remoteObjectInterface = [NSXPCInterface interfaceWithProtocol:@protocol(Echo)];
		[c resume];
		dispatch_semaphore_t done = dispatch_semaphore_create(0);
		[[c remoteObjectProxyWithErrorHandler:^(NSError *e) { printf("error %ld\n", (long)e.code); dispatch_semaphore_signal(done); }]
		    echo:@"nsxpc" numbers:@[ @1, @2, @3 ] reply:^(NSString *s, NSArray *a) {
			printf("NSXPCConnection: %s %s\n", s.UTF8String, [[a componentsJoinedByString:@","] UTF8String]);
			dispatch_semaphore_signal(done);
		}];
		if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) printf("NSXPCConnection: no answer\n");
		[c invalidate];
		printf("end\n");
	}
	return 0;
}
