'use strict';

var Ephy = {};

Ephy.generateAndFillPassword = function() {
    if (!Ephy.shouldRememberPasswords())
        return;

    let doc = document;
    let activeElement = doc.activeElement;

    while (activeElement) {
        if (activeElement.tagName === 'IFRAME' || activeElement.tagName === 'FRAME') {
            try {
                doc = activeElement.contentDocument;
                activeElement = doc.activeElement;
            } catch (e) {
                break;
            }
        } else if (activeElement.shadowRoot && activeElement.shadowRoot.activeElement) {
            activeElement = activeElement.shadowRoot.activeElement;
        } else {
            break;
        }
    }

    if (activeElement && activeElement instanceof HTMLInputElement && !activeElement.readOnly) {
        Ephy.showGeneratePasswordFlyout(activeElement);
    }
};

Ephy.activePasswordFlyout = null;

Ephy.findUsernameElement = function(passwordElement) {
    const form = passwordElement.form;
    if (form) {
        const elements = Array.from(form.elements);
        const index = elements.indexOf(passwordElement);
        for (let i = index - 1; i >= 0; i--) {
            const el = elements[i];
            if (el instanceof HTMLInputElement &&
                ['text', 'email', 'tel', 'url', 'number'].includes(el.type)) {
                return el;
            }
        }
    }

    const container = passwordElement.getRootNode();
    const inputs = Array.from(container.querySelectorAll('input'));
    const index = inputs.indexOf(passwordElement);
    for (let i = index - 1; i >= 0; i--) {
        const el = inputs[i];
        if (el instanceof HTMLInputElement &&
            ['text', 'email', 'tel', 'url', 'number'].includes(el.type)) {
            return el;
        }
    }

    return null;
};

Ephy.findPasswordFields = function(container) {
    return Array.from(container.querySelectorAll('input[type="password"]'));
};

Ephy.saveGeneratedPassword = function(passwordElement, generatedPassword) {
    const origin = window.location.origin;
    let targetOrigin = origin;
    const form = passwordElement.form;
    if (form) {
        try {
            const action = form.getAttribute('action');
            if (action) {
                targetOrigin = new URL(action, window.location).origin;
            }
        } catch (e) {}
    }

    let username = '';
    let usernameField = '';

    const usernameEl = Ephy.findUsernameElement(passwordElement);
    if (usernameEl && usernameEl.value) {
        username = usernameEl.value;
        usernameField = usernameEl.name || usernameEl.id || '';
    }

    if (!username) {
        const profileIdEl = document.getElementById('profileIdentifier');
        if (profileIdEl && profileIdEl.textContent) {
            username = profileIdEl.textContent.trim();
            usernameField = 'identifier';
        } else {
            const container = passwordElement.getRootNode();
            const allTextElements = container.querySelectorAll('div, span, p');
            for (const el of allTextElements) {
                const text = el.textContent ? el.textContent.trim() : '';
                if (text.includes('@') && text.length < 100 && /^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(text)) {
                    username = text;
                    usernameField = 'identifier';
                    break;
                }
            }
        }
    }

    const passwordField = passwordElement.name || passwordElement.id || '';

    Ephy.passwordManager.requestSave(origin, targetOrigin, username, generatedPassword, usernameField, passwordField, true);
};

Ephy.findTargetPasswordFields = function(passwordElement) {
    const container = passwordElement.form || passwordElement.getRootNode();
    const allFields = Ephy.findPasswordFields(container)
        .filter(el => !el.readOnly && el.offsetWidth > 0 && el.offsetHeight > 0);

    const activeIndex = allFields.indexOf(passwordElement);
    if (activeIndex === -1) {
        return [passwordElement];
    }

    const isOld = (el) => {
        const autocomplete = el.getAttribute('autocomplete') || '';
        const ident = (el.name || el.id || el.placeholder || '').toLowerCase();
        return autocomplete.includes('current-password') || 
               ident.includes('old') || 
               ident.includes('current') || 
               ident.includes('existing');
    };

    if (allFields.length === 2) {
        if (isOld(allFields[0])) {
            return [allFields[1]];
        }
        return allFields;
    }

    if (allFields.length === 3) {
        if (isOld(allFields[0]) || activeIndex > 0) {
            return [allFields[1], allFields[2]];
        }
        return [allFields[0]];
    }

    return [passwordElement];
};

Ephy.showGeneratePasswordFlyout = function(passwordElement) {
    if (!Ephy.shouldRememberPasswords())
        return;

    if (Ephy.activePasswordFlyout) {
        Ephy.activePasswordFlyout.dismiss();
    }

    const { mainDiv, innerDiv } = Ephy.DropdownMenu.create(passwordElement, 'ephy-generate-secure-password-container');

    const row = document.createElement('div');
    row.className = 'ephy-dropdown-row';

    const anchor = document.createElement('a');
    anchor.className = 'ephy-dropdown-fill-link';
    anchor.href = '#';

    // Create the Key Icon
    const iconSpan = document.createElement('span');
    iconSpan.className = 'ephy-dropdown-icon';

    const keyIcon = document.createElement('img');
    keyIcon.src = 'ephy-resource:///org/gnome/epiphany/page-icons/password-generator.svg';
    keyIcon.width = 16;
    keyIcon.height = 16;
    iconSpan.appendChild(keyIcon);
    anchor.appendChild(iconSpan);

    // Create the text container with title & subtitle (preview)
    const textDiv = document.createElement('div');
    textDiv.className = 'ephy-dropdown-text';

    const titleSpan = document.createElement('span');
    titleSpan.className = 'ephy-dropdown-title';
    titleSpan.textContent = Ephy._("Use and Save Suggested Password");
    textDiv.appendChild(titleSpan);

    const passSpan = document.createElement('span');
    passSpan.className = 'ephy-dropdown-subtitle';
    textDiv.appendChild(passSpan);

    anchor.appendChild(textDiv);
    row.appendChild(anchor);

    // Create the Refresh Button
    const refreshBtn = document.createElement('button');
    refreshBtn.type = 'button';
    refreshBtn.className = 'ephy-dropdown-refresh-btn';
    refreshBtn.title = Ephy._("Generate new password");

    const refreshIcon = document.createElement('img');
    refreshIcon.src = 'ephy-resource:///org/gnome/epiphany/page-icons/password-generator-refresh.svg';
    refreshIcon.width = 14;
    refreshIcon.height = 14;
    refreshBtn.appendChild(refreshIcon);
    row.appendChild(refreshBtn);
    innerDiv.appendChild(row);

    let generatedPassword = "";

    const updatePassword = () => {
        generatedPassword = Ephy.generateSecurePassword();
        passSpan.textContent = generatedPassword;
    };

    updatePassword();

    const removeMenu = () => {
        const menu = document.getElementById('ephy-generate-secure-password-container');
        if (menu)
            menu.parentNode.removeChild(menu);

        passwordElement.removeEventListener('blur', removeMenu);
        passwordElement.removeEventListener('keydown', onKeyDown);
        document.removeEventListener('mousedown', onDocMouseDown, true);

        if (Ephy.activePasswordFlyout === flyout) {
            Ephy.activePasswordFlyout = null;
        }
    };

    const onKeyDown = (event) => {
        if (event.key === 'Escape') {
            removeMenu();
            event.preventDefault();
        }
    };

    const onDocMouseDown = (event) => {
        const menu = document.getElementById('ephy-generate-secure-password-container');
        if (menu && !menu.contains(event.target) && event.target !== passwordElement) {
            removeMenu();
        }
    };

    const flyout = {
        dismiss: removeMenu
    };
    Ephy.activePasswordFlyout = flyout;

    anchor.addEventListener('mousedown', event => {
        event.preventDefault();
        const targets = Ephy.findTargetPasswordFields(passwordElement);
        for (const target of targets) {
            target.value = generatedPassword;
            target.dispatchEvent(new Event('input', { bubbles: true }));
            target.dispatchEvent(new Event('change', { bubbles: true }));
        }

        Ephy.saveGeneratedPassword(passwordElement, generatedPassword);

        removeMenu();
    }, true);

    refreshBtn.addEventListener('mousedown', event => {
        event.preventDefault();
        event.stopPropagation();
        updatePassword();
    }, true);

    passwordElement.addEventListener('blur', removeMenu);
    passwordElement.addEventListener('keydown', onKeyDown);
    document.addEventListener('mousedown', onDocMouseDown, true);

    document.body.appendChild(mainDiv);
};
 
Ephy.DropdownMenu = class DropdownMenu {
    static #stylesAdded = false;

    static addStyles()
    {
        if (DropdownMenu.#stylesAdded)
            return;

        const styles = `
          .ephy-dropdown {
            position: absolute;
            display: inline-block;
            z-index: 2147483647;
          }

          .ephy-dropdown-content {
            display: block;
            position: absolute;
            padding: 6px 0px;
            background-color: #ffffff;
            background-clip: padding-box;
            border: 1px solid rgba(0, 0, 0, 0.15);
            border-radius: 8px;
            min-width: 200px;
            box-shadow: 0 4px 12px rgba(0, 0, 0, 0.1), 0 1px 3px rgba(0, 0, 0, 0.08);
            z-index: 1;
          }

          .ephy-dropdown-content a {
            color: #2e2e2e;
            padding: 10px 14px;
            text-decoration: none;
            display: flex;
            align-items: center;
            gap: 12px;
            font-family: system-ui, -apple-system, sans-serif;
            font-size: 13.5px;
            cursor: default;
            -webkit-user-modify: read-only ! important;
          }

          .ephy-dropdown-content a:hover {
            background-color: #f3f3f5;
            color: #000000;
          }

          .ephy-dropdown-icon {
            flex-shrink: 0;
            display: flex;
            align-items: center;
            justify-content: center;
            color: #5c5c5c;
          }

          .ephy-dropdown-text {
            display: flex;
            flex-direction: column;
            gap: 2px;
            text-align: left;
          }

          .ephy-dropdown-title {
            display: block;
            font-weight: 600;
            font-size: 13px;
            line-height: 1.2;
          }

          .ephy-dropdown-subtitle {
            display: block;
            font-family: monospace;
            font-size: 11.5px;
            color: #6e6e73;
            line-height: 1.2;
          }

          .ephy-dropdown-row {
            display: flex;
            align-items: center;
            justify-content: space-between;
          }

          .ephy-dropdown-fill-link {
            color: #2e2e2e;
            padding: 10px 14px;
            text-decoration: none;
            display: flex;
            align-items: center;
            gap: 12px;
            font-family: system-ui, -apple-system, sans-serif;
            font-size: 13.5px;
            cursor: default;
            flex-grow: 1;
            -webkit-user-modify: read-only ! important;
          }

          .ephy-dropdown-fill-link:hover {
            background-color: #f3f3f5;
            color: #000000;
          }

          .ephy-dropdown-refresh-btn {
            background: none;
            border: none;
            padding: 8px;
            cursor: default;
            color: #5c5c5c;
            border-radius: 50%;
            display: flex;
            align-items: center;
            justify-content: center;
            margin-right: 8px;
            transition: background-color 0.2s, color 0.2s;
          }

          .ephy-dropdown-refresh-btn:hover {
            background-color: #e4e4e7;
            color: #000000;
          }

          .ephy-dropdown-refresh-btn img {
            transition: filter 0.2s;
          }

          .ephy-dropdown-refresh-btn:hover img {
            filter: brightness(0);
          }
        `;

        const styleSheet = document.createElement("style");
        styleSheet.textContent = styles;
        document.head.appendChild(styleSheet);
        DropdownMenu.#stylesAdded = true;
    }

    static create(inputElement, id)
    {
        DropdownMenu.addStyles();

        const mainDiv = document.createElement('div');
        mainDiv.id = id;
        mainDiv.className = 'ephy-dropdown';

        const elementRect = inputElement.getBoundingClientRect();
        mainDiv.style.width = inputElement.offsetWidth + 'px';
        mainDiv.style.left = (elementRect.left + window.scrollX) + 'px';
        mainDiv.style.top = (elementRect.top + elementRect.height + window.scrollY) + 'px';

        const innerDiv = document.createElement('div');
        innerDiv.className = 'ephy-dropdown-content';
        mainDiv.appendChild(innerDiv);

        return { mainDiv, innerDiv };
    }
};

Ephy.getOpenSearchLinks = function()
{
    const nodes_list = document.querySelectorAll('link[rel="search"][type="application/opensearchdescription+xml"][href][title]');
    return Array.from(nodes_list).map(node => ({'href': node.href, 'title': node.title}));
};

Ephy.getAppleMobileWebAppCapable = function()
{
    for (const meta of document.getElementsByTagName('meta')) {
        // https://developer.apple.com/library/archive/documentation/AppleApplications/Reference/SafariHTMLRef/Articles/MetaTags.html
        if (meta.name === 'apple-mobile-web-app-capable' && meta.getAttribute('content') === 'yes')
            return true;
    }

    return false;
};

Ephy.getWebAppManifestURL = function()
{
    const manifest = document.head.querySelector('link[rel=manifest]');
    return manifest ? manifest.href : null;
};

Ephy.getWebAppTitle = function()
{
    for (const meta of document.getElementsByTagName('meta')) {
        // https://developer.mozilla.org/en-US/docs/Web/HTML/Element/meta/name#standard_metadata_names_defined_in_the_html_specification
        if (meta.name === 'application-name')
            return meta.content;

        // https://developer.apple.com/library/archive/documentation/AppleApplications/Reference/SafariWebContent/ConfiguringWebApplications/ConfiguringWebApplications.html
        if (meta.name === 'apple-mobile-web-app-title')
            return meta.content;

        // https://ogp.me/
        // og:site_name is read from the property attribute (standard), but is
        // commonly seen on the web in the name attribute. Both are supported.
        if (meta.getAttribute('property') === 'og:site_name' || meta.name === 'og:site_name')
            return meta.content;
    }

    // document title
    // Prefer HTML tag over dynamic updates
    const titles = document.head.getElementsByTagName('title');
    if (titles.length > 0) {
      const title = titles[titles.length - 1];

      if (title && title.innerText)
          return title.innerText;
    }
    if (document.title)
        return document.title;

    // set_default_application_title will fallback to the formatted hostname
    return null;
};

Ephy.getWebAppIcon = function(baseURL)
{
    let htmlIconURL = null;
    let msIconURL = null;
    let largestIconSize = 0;
    let iconColor = null;
    const links = document.getElementsByTagName('link');
    const metas = document.getElementsByTagName('meta');

    for (const link of links) {
        if (link.rel === 'icon' || link.rel === 'shortcut icon' || link.rel === 'icon shortcut' || link.rel === 'shortcut-icon' || link.rel === 'apple-touch-icon' || link.rel === 'apple-touch-icon-precomposed') {
            const sizes = link.getAttribute('sizes');

            if (!sizes) {
                if (largestIconSize === 0 && (!htmlIconURL || link.rel === 'apple-touch-icon' || link.rel === 'apple-touch-icon-precomposed'))
                  htmlIconURL = link.href;
                continue;
            }

            if (sizes === 'any') {
                // "any" means a vector, and thus it will always be the largest icon.
                htmlIconURL = link.href;
                break;
            }

            const sizesList = sizes.split(' ');
            for (let size of sizesList) {
                size = size.toLowerCase().split('x');

                // Only accept square icons.
                if (size.length !== 2 || size[0] !== size[1])
                    continue;

                // Only accept icons of 96 px (smallest GNOME HIG app icon) or larger.
                // It's better to defer to other icon discovery methods if smaller
                // icons are returned here.
                if (size[0] >= 92 && size[0] > largestIconSize) {
                    htmlIconURL = link.href;
                    largestIconSize = size[0];
                }
            }
        }
    }

    if (largestIconSize !== 0 && htmlIconURL)
        return { 'url' : new URL(htmlIconURL, baseURL).href, 'color' : null };

    for (const meta of metas) {
        if (meta.name === 'msapplication-TileImage')
            msIconURL = meta.content;
        else if (meta.name === 'msapplication-TileColor')
            iconColor = meta.content;
    }

    // msapplication icon.
    if (msIconURL)
        return { 'url' : new URL(msIconURL, baseURL).href, 'color' : iconColor };

    // html icon without known size
    if (htmlIconURL)
        return { 'url' : new URL(htmlIconURL, baseURL).href, 'color' : null };

    // Last ditch effort: just fallback to the default favicon location.
    return { 'url' : new URL('/favicon.ico', baseURL).href, 'color' : null };
};

Ephy.PreFillUserMenu = class PreFillUserMenu
{
    #manager;
    #formAuth;
    #userElement;
    #users;
    #passwordElement;
    #selected = null;
    #wasEdited = false;

    constructor(manager, formAuth, users)
    {
        this.#manager = manager;
        this.#formAuth = formAuth;
        this.#userElement = formAuth.usernameNode;
        this.#users = users;
        this.#passwordElement = formAuth.passwordNode;

        this.#userElement.addEventListener('input', this.#onInput.bind(this), true);
        this.#userElement.addEventListener('mouseup', this.#onMouseUp.bind(this), false);
        this.#userElement.addEventListener('keydown', this.#onKeyDown.bind(this), false);
        this.#userElement.addEventListener('change', this.#removeMenu, false);
        this.#userElement.addEventListener('blur', this.#removeMenu, false);
    }

    #onInput(event)
    {
        if (this.#manager.isAutoFilling(this.#userElement))
            return;

        this.#wasEdited = true;
        this.#removeMenu();
        this.#showMenu(false);
    }

    #onMouseUp(event)
    {
        if (document.getElementById('ephy-user-choices-container'))
            return;

        this.#showMenu(!this.#wasEdited);
    }

    #onKeyDown(event)
    {
        if (event.key === 'Escape') {
            this.#removeMenu();
            return;
        }

        if (event.key !== 'ArrowDown' && event.key !== 'ArrowUp')
            return;

        const container = document.getElementById('ephy-user-choices-container');
        if (!container) {
            this.#showMenu(!this.#wasEdited);
            return;
        }

        let newSelect = null;
        if (this.#selected)
            newSelect = event.key !== 'ArrowUp' ? this.#selected.previousSibling : this.#selected.nextSibling;

        if (!newSelect)
            newSelect = event.key !== 'ArrowUp' ? container.firstElementChild.lastElementChild : container.firstElementChild.firstElementChild;

        if (newSelect) {
            this.#selected = newSelect;
            this.#userElement.value = this.#selected.firstElementChild.textContent;
            this.#usernameSelected();
        } else {
            this.#passwordElement.value = '';
        }

        event.preventDefault();
    }

    #showMenu(showAll)
    {
        const { mainDiv, innerDiv } = Ephy.DropdownMenu.create(this.#userElement, 'ephy-user-choices-container');

        this.#selected = null;
        for (const user of this.#users) {
            if (!showAll && !user.startsWith(this.#userElement.value))
                continue;

            const link = document.createElement('a');
            innerDiv.appendChild(link);

            if (user === this.#userElement.value)
                this.#selected = link;

            link.textContent = user;

            link.addEventListener('mousedown', event => {
                this.#userElement.value = user;
                this.#selected = link;
                this.#removeMenu();
                this.#usernameSelected();
            }, true);
        }

        document.body.appendChild(mainDiv);

        if (!this.#selected)
            this.#passwordElement.value = '';
    }

    #removeMenu()
    {
        const menu = document.getElementById('ephy-user-choices-container');
        if (menu)
            menu.parentNode.removeChild(menu);
    }

    #usernameSelected()
    {
        this.#formAuth.username = this.#userElement.value;
        this.#passwordElement.value = '';
        this.#manager.preFill(this.#formAuth);
    }
};

Ephy.formControlsAssociated = function(pageID, frameID, elements, serializer)
{
    let formElements = [];

    for (const element of elements) {
        if (!(element instanceof HTMLFormElement))
            continue;

        if (!Ephy.FormManager.managerForForm(element)) {
            const formManager = new Ephy.FormManager(pageID, frameID, element, serializer);
            formManager.preFillForms();
        }

        formElements.push(element);
    }

    // This function is called in two scenarios:
    //
    // 1) Form is created. One of the elements will be an HTMLFormElement. We
    //    would have found it above and created a FormManager.
    // 2) Elements are moved between existing forms. The FormManager should
    //    already exist from a previous call to this function.
    //
    // WebKit may batch updates together before eventually firing the form
    // controls associated event later on, so possibly there could be multiple
    // forms here, and both scenarios could be happening at the same time.
    for (const element of elements) {
        if (element instanceof HTMLFormElement)
            continue;

        // We want to find each parent form element and process it only once.
        // Anything in formElements has already been processed.
        const formElement = element.closest('form');
        if (formElement && !formElements.includes(formElement)) {
            if (!formElement instanceof HTMLFormElement) {
                Ephy.log('Attempted to find parent HTMLFormElement, but found something else instead; this is probably an Epiphany bug');
                continue;
            }
            formElements.push(formElement);

            const manager = Ephy.FormManager.managerForForm(formElement);
            if (!manager) {
                Ephy.log('Missing form manager for a form element that should have one already; this is probably an Epiphany bug');
                continue;
            }
            manager.preFillForms();
        }
    }
};

Ephy.observePasswordFields = function(pageID, frameID, serializer)
{
    if (Ephy._observingPasswordFields)
        return;
    Ephy._observingPasswordFields = true;

    const checkPasswordFields = () => {
        const passwords = Ephy.findPasswordFields(document);
        if (!passwords.length)
            return;

        const formsToPrefill = new Set();
        for (const el of passwords) {
            formsToPrefill.add(el.form || document);
        }

        for (const form of formsToPrefill) {
            let manager = Ephy.FormManager.managerForForm(form);
            if (!manager)
                manager = new Ephy.FormManager(pageID, frameID, form, serializer);
            manager.preFillForms();
        }
    };

    const nodeHasPasswordField = (node) => {
        if (!(node instanceof Element))
            return false;
        if (node instanceof HTMLInputElement && node.type === 'password')
            return true;
        return node.querySelector('input[type="password"]') !== null;
    };

    const startObserver = () => {
        checkPasswordFields();

        const target = document.documentElement || document;
        if (!target)
            return;

        const observer = new MutationObserver((mutations) => {
            let addedPassword = false;
            let removedPassword = false;

            for (const mutation of mutations) {
                if (mutation.type === 'attributes') {
                    if (mutation.target instanceof HTMLInputElement && mutation.target.type === 'password')
                        addedPassword = true;
                    continue;
                }
                for (const node of mutation.addedNodes) {
                    if (nodeHasPasswordField(node)) {
                        addedPassword = true;
                        break;
                    }
                }
                for (const node of mutation.removedNodes) {
                    if (nodeHasPasswordField(node)) {
                        removedPassword = true;
                        break;
                    }
                }
            }

            if (removedPassword) {
                for (const manager of Ephy.FormManager.managers)
                    manager.handlePendingSubmission();
            }

            if (addedPassword)
                checkPasswordFields();
        });

        observer.observe(target, { childList: true, subtree: true, attributes: true, attributeFilter: ['type'] });
    };

    if (document.readyState === 'loading')
        document.addEventListener('DOMContentLoaded', startObserver, { once: true });
    else
        startObserver();
};

Ephy.handleFormSubmission = function(pageID, frameID, form)
{
    // FIXME: Find out: is it really possible to have multiple frames with same window object???
    let formManager = null;
    for (const manager of Ephy.FormManager.managers) {
        if (manager.frameID() === frameID && manager.form() === form) {
            formManager = manager;
            break;
        }
    }

    if (!formManager)
        formManager = new Ephy.FormManager(pageID, frameID, form);

    formManager.handleFormSubmission();
};

Ephy.hasModifiedForms = function()
{
    for (const form of document.forms) {
        let modifiedInputElement = false;
        for (const element of form.elements) {
            if (!Ephy.isEdited(element))
                continue;

            if (element instanceof HTMLTextAreaElement)
                return !!element.value;

            if (element instanceof HTMLInputElement) {
                // A small heuristic here. If there's only one input element
                // modified and it does not have a lot of text the user is
                // likely not very interested in saving this work, so do
                // nothing (e.g. google search input).
                if (element.value.length > 50)
                    return true;
                if (modifiedInputElement)
                    return true;
                modifiedInputElement = true;
            }
        }
    }
};

Ephy.isSandboxedWebContent = function()
{
    // https://github.com/google/security-research/security/advisories/GHSA-mhhf-w9xw-pp9x
    return self.origin === null || self.origin === 'null';
};

Ephy.PasswordManager = class PasswordManager
{
    #pageID;
    #frameID;
    #pendingPromises = [];
    #promiseCounter = 0;

    constructor(pageID, frameID)
    {
        this.#pageID = pageID;
        this.#frameID = frameID;
    }

    #takePendingPromise(id)
    {
        const element = this.#pendingPromises.find(element => element.promiseID === id);
        if (element)
            this.#pendingPromises = this.#pendingPromises.filter(element => element.promiseID !== id);
        return element;
    }

    // Called by ephy-web-process-extension.c
    onQueryResponse(username, password, id)
    {
        Ephy.log(`Received password query response for username=${username}`);

        const element = this.#takePendingPromise(id);
        if (element) {
            if (password)
                element.resolver({username, password});
            else
                element.resolver(null);
        }
    }

    query(origin, targetOrigin, username, usernameField, passwordField)
    {
        if (Ephy.isSandboxedWebContent()) {
            Ephy.log(`Not querying passwords for origin=${origin} because web content is sandboxed`);
            return Promise.resolve(null);
        }

        Ephy.log(`Querying passwords for origin=${origin}, targetOrigin=${targetOrigin}, username=${username}, usernameField=${usernameField}, passwordField=${passwordField}`);

        return new Promise((resolver, reject) => {
            const promiseID = this.#promiseCounter++;
            Ephy.queryPassword(origin, targetOrigin, username, usernameField, passwordField, promiseID, this.#pageID, this.#frameID);
            this.#pendingPromises.push({promiseID, resolver});
        });
    }

    save(origin, targetOrigin, username, password, usernameField, passwordField, isNew)
    {
        if (Ephy.isSandboxedWebContent()) {
            Ephy.log(`Not saving password for origin=${origin} because web content is sandboxed`);
            return;
        }

        Ephy.log(`Saving password for origin=${origin}, targetOrigin=${targetOrigin}, username=${username}, usernameField=${usernameField}, passwordField=${passwordField}, isNew=${isNew}`);

        window.webkit.messageHandlers.passwordManagerSave.postMessage({
            origin, targetOrigin, username, password, usernameField, passwordField, isNew,
            pageID: this.#pageID
        });
    }

    requestSave(origin, targetOrigin, username, password, usernameField, passwordField, isNew)
    {
        if (Ephy.isSandboxedWebContent()) {
            Ephy.log(`Not requesting to save password for origin=${origin} because web content is sandboxed`);
            return;
        }

        Ephy.log(`Requesting to save password for origin=${origin}, targetOrigin=${targetOrigin}, username=${username}, usernameField=${usernameField}, passwordField=${passwordField}, isNew=${isNew}`);

        window.webkit.messageHandlers.passwordManagerRequestSave.postMessage({
            origin, targetOrigin, username, password, usernameField, passwordField, isNew,
            pageID: this.#pageID
        });
    }

    // Called by ephy-web-process-extension.c
    onQueryUsernamesResponse(users, id)
    {
        Ephy.log(`Received query usernames response with users=${users}`);

        const element = this.#takePendingPromise(id);
        if (element)
            element.resolver(users);
    }

    queryUsernames(origin)
    {
        if (Ephy.isSandboxedWebContent()) {
            Ephy.log(`Not querying usernames for origin=${origin} because web content is sandboxed`);
            return Promise.resolve(null);
        }

        Ephy.log(`Requesting usernames for origin=${origin}`);

        return new Promise((resolver, reject) => {
            const promiseID = this.#promiseCounter++;
            Ephy.queryUsernames(origin, promiseID, this.#pageID, this.#frameID);
            this.#pendingPromises.push({promiseID, resolver});
        });
    }
};

Ephy.FormManager = class FormManager
{
    static managers = [];

    #pageID;
    #frameID;
    #form;
    #passwordFormMessageSerializer;
    #preFillUserMenu = null;
    #elementBeingAutoFilled = null;
    #submissionHandled = false;
    #cachedFormAuth = null;
    #lastSubmittedKey = null;

    constructor(pageID, frameID, form, serializer)
    {
        this.#pageID = pageID;
        this.#frameID = frameID;
        this.#form = form;
        this.#passwordFormMessageSerializer = serializer;

        this.#form.addEventListener('focus', this.#formFocused.bind(this), true);
        this.#form.addEventListener('input', this.#onInputChanged.bind(this), true);
        this.#form.addEventListener('change', this.#onInputChanged.bind(this), true);
        this.#form.addEventListener('keydown', this.#onKeyDown.bind(this), true);
        this.#form.addEventListener('click', this.#onClick.bind(this), true);
        window.addEventListener('pagehide', this.handlePendingSubmission.bind(this));

        Ephy.FormManager.managers.push(this);
    }

    static managerForForm(element)
    {
        return Ephy.FormManager.managers.find((manager) => manager.#form === element);
    }

    frameID()
    {
        return this.#frameID;
    }

    form()
    {
        return this.#form;
    }

    isAutoFilling(element)
    {
        return this.#elementBeingAutoFilled === element;
    }

    #onInputChanged(event)
    {
        if (!(event.target instanceof HTMLInputElement))
            return;

        if (this.isAutoFilling(event.target))
            return;

        const formAuth = this.#generateFormAuth(false);
        if (formAuth && formAuth.password) {
            this.#cachedFormAuth = {
                origin: formAuth.origin,
                targetOrigin: formAuth.targetOrigin,
                username: formAuth.username,
                usernameField: formAuth.usernameField,
                password: formAuth.password,
                passwordField: formAuth.passwordField,
            };
            const key = `${formAuth.origin}|${formAuth.username || ''}|${formAuth.password}`;
            if (key !== this.#lastSubmittedKey)
                this.#submissionHandled = false;
        }
    }

    #onKeyDown(event)
    {
        if (event.key !== 'Enter')
            return;
        if (!(event.target instanceof HTMLInputElement))
            return;
        if (!this.#cachedFormAuth || !this.#cachedFormAuth.password)
            return;

        setTimeout(() => this.handlePendingSubmission(), 0);
    }

    #onClick(event)
    {
        if (!this.#cachedFormAuth || !this.#cachedFormAuth.password)
            return;
        if (!(event.target instanceof Element))
            return;

        const button = event.target.closest('button, input[type="submit"], input[type="button"], [role="button"]');
        if (!button)
            return;

        // Ignore password visibility toggle buttons (e.g. Show/Hide Password).
        const passwordFields = this.#findPasswordFields();
        const passwordNodesBefore = passwordFields ? passwordFields.map(f => f.element) : [];

        setTimeout(() => {
            for (const node of passwordNodesBefore) {
                if (node.isConnected && node.type !== 'password')
                    return;
            }
            this.handlePendingSubmission();
        }, 150);
    }

    handlePendingSubmission()
    {
        if (!this.#cachedFormAuth || !this.#cachedFormAuth.password)
            return;

        this.handleFormSubmission();
    }

    preFillForms()
    {
        if (!Ephy.shouldRememberPasswords())
            return;

        if (this.#cachedFormAuth && this.#cachedFormAuth.password) {
            const currentAuth = this.#generateFormAuth(true);
            if (!currentAuth || !currentAuth.passwordNode || currentAuth.passwordNode.value)
                return;
        }

        const formAuth = this.#generateFormAuth(true);
        if (!formAuth) {
            Ephy.log('No pre-fillable/hookable form found');
            return;
        }

        Ephy.log('Hooking and pre-filling a form');

        if (formAuth.usernameNode) {
            Ephy.passwordManager.queryUsernames(formAuth.origin).then(users => {
                if (users.length > 1) {
                    Ephy.log('More than one saved username, hooking menu for choosing which one to select');
                    this.#preFillUserMenu = new Ephy.PreFillUserMenu(this, formAuth, users);
                } else if (users.length === 1) {
                    formAuth.username = users[0];
                }
                this.preFill(formAuth);
            });
        } else {
            this.preFill(formAuth);
        }
    }

    preFill(formAuth)
    {
        if (!Ephy.shouldRememberPasswords())
            return;

        Ephy.passwordManager.query(
            formAuth.origin,
            formAuth.targetOrigin,
            formAuth.username,
            formAuth.usernameField,
            formAuth.passwordField).then(authInfo => {
                if (!authInfo) {
                    Ephy.log('No passwords found for user ' + formAuth.username + ' at origin ' + formAuth.origin);
                    return;
                }

                this.#handlePasswordQuerySuccessResponse(formAuth, authInfo);
            }
        );
    }

    handleFormSubmission()
    {
        if (!Ephy.shouldRememberPasswords())
            return;

        if (this.#submissionHandled)
            return;

        let formAuth = this.#generateFormAuth(false);
        if (!formAuth || !formAuth.password)
            formAuth = this.#cachedFormAuth;
        if (!formAuth || !formAuth.password)
            return;

        const key = `${formAuth.origin}|${formAuth.username || ''}|${formAuth.password}`;
        if (key === this.#lastSubmittedKey)
            return;

        this.#submissionHandled = true;
        this.#lastSubmittedKey = key;
        this.#cachedFormAuth = null;

        let permission = Ephy.permissionsManager.permission(Ephy.PermissionType.SAVE_PASSWORD, formAuth.origin);
        if (permission === Ephy.Permission.DENY) {
            Ephy.log('User/password storage permission previously denied. Not asking about storing.');
            return;
        }

        if (permission === Ephy.Permission.UNDECIDED && Ephy.isWebApplication())
            permission = Ephy.Permission.PERMIT;

        Ephy.passwordManager.query(
            formAuth.origin,
            formAuth.targetOrigin,
            formAuth.username,
            formAuth.usernameField,
            formAuth.passwordField).then(authInfo => {
                if (authInfo) {
                    if (authInfo.username === formAuth.username && authInfo.password === formAuth.password) {
                        Ephy.log('User/password already stored. Not asking about storing.');
                        return;
                    }

                    if (permission === Ephy.Permission.PERMIT) {
                        Ephy.log('User/password not yet stored. Storing.');
                        Ephy.passwordManager.save(formAuth.origin,
                                                  formAuth.targetOrigin,
                                                  formAuth.username,
                                                  formAuth.password,
                                                  formAuth.usernameField,
                                                  formAuth.passwordField,
                                                  false);
                        return;
                    }

                    Ephy.log('User/password not yet stored. Asking about storing.');
                } else {
                    Ephy.log('No result on query; asking whether we should store.');
                }

                Ephy.passwordManager.requestSave(formAuth.origin,
                                                 formAuth.targetOrigin,
                                                 formAuth.username,
                                                 formAuth.password,
                                                 formAuth.usernameField,
                                                 formAuth.passwordField,
                                                 authInfo === null);
            }
        );
    }

    #getFormAction()
    {
        // We used to naively access this.#form.action to get the action
        // attribute of the form, which works 99% of the time, but fails if any
        // input element of the form is named "action". We don't want to get
        // that by mistake, so we can't rely on the JavaScript property. See:
        // https://gitlab.gnome.org/GNOME/epiphany/-/issues/2114
        // https://stackoverflow.com/questions/18100630/
        //
        // One disadvantage of manually querying the attribute value rather
        // than directly accessing the property is the value may be a relative
        // path rather than a URL, so let's always convert to URL here.
        //
        // This may not actually be the real action of the form submission,
        // because the submitter element gets to override the action. However,
        // we don't know which element will be submitted yet, so we cannot
        // consider that for autofill purposes. It's OK because the target URL
        // we save into the password manager is only a heuristic.

        if (!(this.#form instanceof HTMLFormElement))
            return null;

        const action = this.#form.getAttribute('action');
        return action ? new URL(action, window.location) : null;
    }

    static #isNewPasswordElement(element)
    {
        const autocomplete = element.getAttribute('autocomplete');
        return autocomplete ? autocomplete.includes('new-password') : false;
    }

    _newPasswordElementFocused(event)
    {
        Ephy.showGeneratePasswordFlyout(event.target);
    }

    #containsPasswordElement()
    {
        if (this.#form instanceof HTMLFormElement) {
            for (const element of this.#form.elements) {
                if (element instanceof HTMLInputElement) {
                    if (element.type === 'password' || element.type === 'adminpw')
                        return true;
                }
            }
            return false;
        }

        return this.#form.querySelector('input[type="password"], input[type="adminpw"]') !== null;
    }

    #formFocused(event)
    {
        if (!this.#passwordFormMessageSerializer || !this.#containsPasswordElement())
            return;

        let isFormActionInsecure = false;
        const actionURL = this.#getFormAction();
        if (actionURL) {
            if (actionURL.protocol === 'http:') {
                // We trust localhost to be local since glib!616.
                const parts = actionURL.hostname.split('.');
                if (parts.length > 0) {
                    const tld = parts[parts.length - 1];
                    isFormActionInsecure = tld !== '127.0.0.1' && tld !== '::1' && tld !== 'localhost';
                }
            }
        }
        window.webkit.messageHandlers.passwordFormFocused.postMessage(this.#passwordFormMessageSerializer(this.#pageID, isFormActionInsecure));
    }

    #findPasswordFields()
    {
        let elements = Ephy.findPasswordFields(this.#form);
        if (!(this.#form instanceof HTMLFormElement))
            elements = elements.filter(element => !element.form);

        if (elements.length > 3)
            return null;

        const formElements = this.#form instanceof HTMLFormElement ? Array.from(this.#form.elements) : [];
        return elements.map(element => ({
            'element': element,
            'index': formElements.indexOf(element)
        }));
    }

    // forAutofill is true if we are loading the page and autofilling saved
    // passwords, and false if we are submitting the page and prompting the
    // user to save submitted passwords.
    #findFormAuthElements(forAutofill)
    {
        if (!Ephy.shouldRememberPasswords())
            return null;

        const passwordNodes = this.#findPasswordFields();
        if (!passwordNodes || !passwordNodes.length)
            return null;

        const usernameNode = Ephy.findUsernameElement(passwordNodes[0].element);

        if (forAutofill) {
            for (let node of passwordNodes) {
                if (Ephy.FormManager.#isNewPasswordElement(node.element)) {
                    node.element.addEventListener('focus', this._newPasswordElementFocused.bind(this), true);
                    break;
                }
            }
        }
        // Choose password field that contains the password that we want to store
        // To do that, we compare the field values. We can only do this when user
        // submits login data, because otherwise all the fields are empty. In that
        // case just pick the first field.
        let passwordNodeIndex = 0;
        if (forAutofill && passwordNodes.length > 1) {
            const visibleIndex = passwordNodes.findIndex(node => {
                const el = node.element;
                return el.offsetWidth > 0 && el.offsetHeight > 0;
            });
            if (visibleIndex >= 0)
                passwordNodeIndex = visibleIndex;
        } else if (!forAutofill && passwordNodes.length !== 1) {
            for (const node of passwordNodes) {
                if (Ephy.FormManager.#isNewPasswordElement(node.element))
                    return { 'usernameNode' : usernameNode, 'passwordNode' : node };
            }

            // Get values of all password fields.
            const passwords = [];
            for (let i = passwordNodes.length - 1; i >= 0; i--)
                passwords[i] = passwordNodes[i].element.value;

            if (passwordNodes.length === 2) {
                // If there are two password fields, assume that the form has either
                // Password and Confirm password fields, or Old password and New password.
                // That can be guessed by comparing values in the fields. If they are
                // different, we assume that the second password is "new" and use it.
                // If they match, then just take the first field.
                if (passwords[0] === passwords[1]) {
                    // Password / Confirm password.
                    passwordNodeIndex = 0;
                } else {
                    // Old password / New password.
                    passwordNodeIndex = 1;
                }
            } else if (passwordNodes.length === 3) {
                // This is probably a complete Old password, New password, Confirm
                // new password case. Here we assume that if two fields have the same
                // value, then it's the new password and we should take it. A special
                // case is when all 3 passwords are different. We don't know what to
                // do in this case, so just reject the form.
                if (passwords[0] === passwords[1] && passwords[1] === passwords[2]) {
                    // All values are same.
                    passwordNodeIndex = 0;
                } else if (passwords[0] === passwords[1]) {
                    // New password / Confirm new password / Old password.
                    passwordNodeIndex = 0;
                } else if (passwords[0] === passwords[2]) {
                    // New password / Old password / Confirm new password.
                    passwordNodeIndex = 0;
                } else if (passwords[1] === passwords[2]) {
                    // Old password / New password / Confirm new password.
                    passwordNodeIndex = 1;
                } else {
                    // All values are different. Reject the form.
                    passwordNodeIndex = -1;
                }
            }
        }

        let passwordNode = null;
        if (passwordNodeIndex >= 0)
            passwordNode = passwordNodes[passwordNodeIndex].element;

        if (!passwordNode)
            return null;

        return { 'usernameNode' : usernameNode, 'passwordNode' : passwordNode };
    }

    #generateFormAuth(forAutofill) {
        const formAuth = this.#findFormAuthElements(forAutofill);
        if (formAuth === null)
            return null;

        formAuth.origin = new URL(String(window.location)).origin;
        try {
            formAuth.targetOrigin = this.#getFormAction().origin;
        } catch {
            formAuth.targetOrigin = formAuth.origin;
        }

        formAuth.username = null;
        if (formAuth.usernameNode && formAuth.usernameNode.value)
            formAuth.username = formAuth.usernameNode.value;

        formAuth.usernameField = null;
        if (formAuth.usernameNode) {
            // The name attribute is obsoleted by ID, but lots of websites have
            // missed that memo, so we should check both. We'll check name
            // before ID for compatibility with passwords saved by old versions
            // of Epiphany.
            if (formAuth.usernameNode.name)
                formAuth.usernameField = formAuth.usernameNode.name;
            else if (formAuth.usernameNode.id)
                formAuth.usernameField = formAuth.usernameNode.id;
        }

        formAuth.password = formAuth.passwordNode.value;
        formAuth.passwordField = formAuth.passwordNode.name || formAuth.passwordNode.id || null;

        return formAuth;
    }

    #autoFillElement(element, value) {
        this.#elementBeingAutoFilled = element;
        Ephy.autoFill(element, value);
        element.dispatchEvent(new Event('input', { bubbles: true }));
        element.dispatchEvent(new Event('change', { bubbles: true }));
        this.#elementBeingAutoFilled = null;
    }

    #protectFormElement(element, value) {
        // Some misguided websites attempt to subvert password managers by
        // deleting autofilled values. If any FormManager has autofilled into an
        // input element, we should block the website from clearing it.
        //
        // Unfortunately this cannot be detected via an input or change event,
        // because HTMLInputElement only fires these events when the form values
        // are modified by the user, not when modified programmatically by
        // JavaScript.
        //
        // I tried using Object.defineProperty() to override the input element's
        // set function, as recommended by https://stackoverflow.com/a/55033939,
        // but this does not work. I'm not sure why.
        //
        // HTMLInputElement actually already has code to detect this scenario.
        // If the value is cleared by JavaScript rather than by the user, it
        // will call WebChromeClient::didProgrammaticallyClearTextFormControl.
        // Currently WebKit doesn't do anything with that event, but we could
        // pretty easily plumb it to InjectedBundlePageFormClient ->
        // APIInjectedBundleFormClient -> WebKitWebFormManager and create a
        // signal there for Epiphany to watch. This would probably be ideal.
        //
        // But it's even easier to just poll the element on an interval for a
        // few seconds. In practice, websites that try to clobber the autofilled
        // value will do so immediately. Wakeups are awful for battery life, so
        // stop after 5 seconds.
        let id = setInterval(() => {
            if (element.value === '') {
                Ephy.log(`Protected input ${element.id} has been cleared, re-autofilling...`);
                this.#autoFillElement(element, value);
            }
        }, 50); // 50 milliseconds

        setTimeout(() => {
            if (id !== 0) {
                clearInterval(id);
                id = 0;
            }
        }, 5000); // 5 seconds

        // Stop monitoring if the user edits the field, so we don't
        // re-autocomplete an autocompletion deleted by the user.
        element.addEventListener('input', (event) => {
            if (!event.isTrusted)
                return;
            if (id !== 0) {
                clearInterval(id);
                id = 0;
            }
        });
    }

    #handlePasswordQuerySuccessResponse(formAuth, authInfo) {
        Ephy.log('Received success on password query for user ' + authInfo.username + ' with password (hidden)');

        if (formAuth.usernameNode && authInfo.username) {
            this.#autoFillElement(formAuth.usernameNode, authInfo.username);
            Ephy.log(`Autofilled usernameNode ${formAuth.usernameNode.id} with username ${authInfo.username}`);
            this.#protectFormElement(formAuth.usernameNode, authInfo.username);
        }

        if (authInfo.password) {
            this.#autoFillElement(formAuth.passwordNode, authInfo.password);
            Ephy.log(`Autofilled passwordNode ${formAuth.passwordNode.id} with password (hidden)`);
            this.#protectFormElement(formAuth.passwordNode, authInfo.password);
        }
    }
};
