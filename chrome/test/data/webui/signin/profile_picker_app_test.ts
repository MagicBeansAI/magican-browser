// Copyright 2020 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import 'chrome://profile-picker/profile_picker.js';

import type {ProfilePickerAppElement} from 'chrome://profile-picker/profile_picker.js';
import {ManageProfilesBrowserProxyImpl, navigateTo, Routes} from 'chrome://profile-picker/profile_picker.js';
import {webUIListenerCallback} from 'chrome://resources/js/cr.js';
import {loadTimeData} from 'chrome://resources/js/load_time_data.js';
import {assertEquals, assertFalse, assertTrue} from 'chrome://webui-test/chai_assert.js';
import {microtasksFinished, whenCheck} from 'chrome://webui-test/test_util.js';

import {TestManageProfilesBrowserProxy} from './test_manage_profiles_browser_proxy.js';

suite('ProfilePickerAppTest', function() {
  let testElement: ProfilePickerAppElement;
  let browserProxy: TestManageProfilesBrowserProxy;
  const originalCreationFlags = {
    isProfileCreationAllowed: loadTimeData.getBoolean('isProfileCreationAllowed'),
    isForceSigninEnabled: loadTimeData.getBoolean('isForceSigninEnabled'),
  };

  function resetTestElement(route: Routes) {
    document.body.innerHTML = window.trustedTypes!.emptyHTML;
    navigateTo(route);
    testElement = document.createElement('profile-picker-app');
    document.body.appendChild(testElement);
  }

  setup(function() {
    browserProxy = new TestManageProfilesBrowserProxy();
    ManageProfilesBrowserProxyImpl.setInstance(browserProxy);

    resetTestElement(Routes.MAIN);
  });

  teardown(function() {
    document.body.innerHTML = window.trustedTypes!.emptyHTML;
    loadTimeData.overrideValues(originalCreationFlags);
  });

  async function assertLocalProfileRequested() {
    const [color] = await browserProxy.whenCalled('continueWithoutAccount');
    assertEquals(browserProxy.profileThemeInfo.color, color);
    assertEquals(1, browserProxy.getCallCount('getNewProfileSuggestedThemeInfo'));
    assertEquals(1, browserProxy.getCallCount('continueWithoutAccount'));
    assertEquals(0, browserProxy.getCallCount('selectNewAccount'));
    assertEquals(0, browserProxy.getCallCount('recordSignInPromoImpression'));
    assertFalse(!!testElement.shadowRoot.querySelector('profile-type-choice'));
    assertTrue(testElement.profileCreationInProgress);
  }

  test('ProfilePickerMainView', async function() {
    assertEquals(
        testElement.shadowRoot.querySelectorAll('[slot=view]').length, 1);
    const mainView =
        testElement.shadowRoot.querySelector('profile-picker-main-view')!;
    await whenCheck(mainView, () => mainView.classList.contains('active'));
    await browserProxy.whenCalled('initializeMainView');

    const profilesWrapper = mainView.$.profilesWrapper;
    assertTrue(profilesWrapper.hidden);

    webUIListenerCallback(
        'profiles-list-changed', [browserProxy.profileSample]);
    await microtasksFinished();
    assertFalse(profilesWrapper.hidden);

    const profilesContainer =
        profilesWrapper.querySelector<HTMLElement>('#profilesContainer')!;
    assertEquals(profilesContainer.querySelectorAll('profile-card').length, 1);
    assertFalse(mainView.$.addProfile.hidden);
    mainView.$.addProfile.click();
    await assertLocalProfileRequested();
  });

  test('GoogleChoiceDisabledByProductFlags', async function() {
    assertFalse(loadTimeData.getBoolean('signInProfileCreationFlowSupported'));
    assertFalse(loadTimeData.getBoolean('isBrowserSigninAllowed'));
    resetTestElement(Routes.NEW_PROFILE);
    await assertLocalProfileRequested();
  });

  test('ProfileCreationNotAllowed', async function() {
    loadTimeData.overrideValues({
      isProfileCreationAllowed: false,
    });
    resetTestElement(Routes.NEW_PROFILE);
    assertEquals(
        testElement.shadowRoot.querySelectorAll('[slot=view]').length, 1);
    const mainView =
        testElement.shadowRoot.querySelector('profile-picker-main-view')!;
    await whenCheck(mainView, () => mainView.classList.contains('active'));
  });

  test('ForceSignInShowsManagedRestriction', async function() {
    loadTimeData.overrideValues({
      isProfileCreationAllowed: true,
      isForceSigninEnabled: true,
    });
    resetTestElement(Routes.NEW_PROFILE);
    const mainView =
        testElement.shadowRoot.querySelector('profile-picker-main-view')!;
    await whenCheck(mainView, () => mainView.classList.contains('active'));
    const restriction =
        mainView.shadowRoot.querySelector('#managedSigninRestriction');
    assertTrue(!!restriction);
    assertTrue(restriction.textContent!.includes('requires browser sign-in'));
    assertTrue(mainView.$.addProfile.hidden);
    assertEquals(0, browserProxy.getCallCount('selectNewAccount'));
    assertEquals(0, browserProxy.getCallCount('continueWithoutAccount'));
  });

  test('CreateLocalProfileIgnoresRepeatedNavigation', async function() {
    resetTestElement(Routes.NEW_PROFILE);
    navigateTo(Routes.NEW_PROFILE);
    await assertLocalProfileRequested();
  });
});
