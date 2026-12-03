// Copyright 2020 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import 'chrome://profile-picker/lazy_load.js';

import type {ProfileTypeChoiceElement} from 'chrome://profile-picker/lazy_load.js';
import {ManageProfilesBrowserProxyImpl} from 'chrome://profile-picker/profile_picker.js';
import type {CrButtonElement} from 'chrome://resources/cr_elements/cr_button/cr_button.js';
import {assertEquals, assertTrue} from 'chrome://webui-test/chai_assert.js';
import {isChildVisible, microtasksFinished} from 'chrome://webui-test/test_util.js';

import {TestManageProfilesBrowserProxy} from './test_manage_profiles_browser_proxy.js';

suite('ProfileTypeChoiceTest', function() {
  let choice: ProfileTypeChoiceElement;
  let browserProxy: TestManageProfilesBrowserProxy;

  setup(function() {
    browserProxy = new TestManageProfilesBrowserProxy();
    ManageProfilesBrowserProxyImpl.setInstance(browserProxy);
    document.body.innerHTML = window.trustedTypes!.emptyHTML;
    choice = document.createElement('profile-type-choice');
    choice.profileThemeInfo = browserProxy.profileThemeInfo;
    document.body.append(choice);
  });

  test('BackButton', function() {
    assertTrue(isChildVisible(choice, '#backButton'));
  });

  test('SignInButton', function() {
    assertTrue(isChildVisible(choice, '#signInButton'));
  });

  test('NotNowButton', function() {
    assertTrue(isChildVisible(choice, '#notNowButton'));
  });

  test('UsesSuggestedTheme', async function() {
    await choice.updateComplete;
    const header = choice.shadowRoot.querySelector('#headerContainer')!;
    const style = getComputedStyle(header);
    assertEquals(
        browserProxy.profileThemeInfo.themeFrameColor,
        style.getPropertyValue('--theme-frame-color').trim());
    assertEquals(
        browserProxy.profileThemeInfo.themeFrameTextColor,
        style.getPropertyValue('--theme-text-color').trim());
  });

  test('SignInStartsAccountSelectionAndDisablesOtherActions', async function() {
    await choice.updateComplete;
    const signInButton =
        choice.shadowRoot.querySelector<CrButtonElement>('#signInButton')!;
    const notNowButton =
        choice.shadowRoot.querySelector<CrButtonElement>('#notNowButton')!;
    signInButton.click();
    const [color] = await browserProxy.whenCalled('selectNewAccount');
    assertEquals(browserProxy.profileThemeInfo.color, color);
    await microtasksFinished();
    assertTrue(choice.profileCreationInProgress);
    assertTrue(signInButton.disabled);
    assertTrue(notNowButton.disabled);
    assertTrue(choice.$.backButton.disabled);
  });

  test('VerifySignInPromoImpressionRecorded', function() {
    return browserProxy.whenCalled('recordSignInPromoImpression');
  });
});
