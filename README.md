# ![Logo](chrome/app/theme/chromium/product_logo_64.png) Chromium

Chromium is an open-source browser project that aims to build a safer, faster,
and more stable way for all users to experience the web.

The project's web site is https://www.chromium.org.

To check out the source code locally, don't use `git clone`! Instead,
follow [the instructions on how to get the code](docs/get_the_code.md).

Documentation in the source is rooted in [docs/README.md](docs/README.md).

Learn how to [Get Around the Chromium Source Code Directory
Structure](https://www.chromium.org/developers/how-tos/getting-around-the-chrome-source-code).

For historical reasons, there are some small top level directories. Now the
guidance is that new top level directories are for product (e.g. Chrome,
Android WebView, Ash). Even if these products have multiple executables, the
code should be in subdirectories of the product.



If you found a bug, please file it at https://crbug.com/new.

### Feed-first in a macOS Dev build

The packaged Feed acquires its native session after you sign in from Magican's
login page. Its Keychain item is separate from older Desktop sign-ins and from
other browser profiles. Keychain access is tied to the app's code signature.
After replacing an ad-hoc build or re-signing it, Feed may offer **Sign in** or
**Reconnect**. Its background read never opens a Keychain prompt or retries an
access denial. Start the sign-in explicitly from Feed to reconnect.
