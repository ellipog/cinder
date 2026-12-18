# Cinder

Acta board: aaen-studios/cinder

## Plugin UI

Add reusable UI controls to the public plugin SDK first. In the same change:

- Expose a named builder in `sdk.calx` and document its values, events, supported mount points and fallbacks in `docs/plugins/ui.md`.
- Keep drawing, hit testing, gestures, shared assets and dismissal in Cinder. Use explicit node types or roles, not plugin names, reserved keys or handler naming conventions.
- Use the public API in the plugin that needs the control. Leave only content, state and application logic in the plugin.
- Exercise the control from a second plugin or an independent SDK fixture through the host. Check the installed SDK as well as the checkout.
