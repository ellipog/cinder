## Try the demo

The host tests send a text event to the plugin. **Greeting** sets the prefix and **Shout** switches the result to uppercase. The demo also provides an echo service for other plugins.

## Run the host tests

Run `make test-host` from the repository root to exercise the plugin outside Discord. The tests use a local server to check how the host handles pending requests and cancellations.
