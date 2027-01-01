/* SPDX-License-Identifier: MIT */
(() => {
    'use strict';

    const disclosures = 'details';

    function reveal(hash, scroll = false)
    {
        let identifier;
        try
        {
            identifier = decodeURIComponent(hash.replace(/^#/, ''));
        }
        catch
        {
            return;
        }
        const target = document.getElementById(identifier);
        if (!target || !target.closest('.tiny-schema'))
            return;
        for (let parent = target; parent; parent = parent.parentElement)
        {
            if (parent.matches(disclosures))
                parent.open = true;
        }
        if (scroll)
        {
            // Schema targets live just inside a disclosure; keep its heading visible.
            const destination = target.matches('.tiny-schema-schema') ?
                target.closest(disclosures) || target :
                target;
            destination.scrollIntoView({block: 'start', behavior: 'instant'});
        }
    }

    function initialize()
    {
        document.querySelectorAll('.tiny-schema').forEach(root => {
            const toolbar = root.querySelector(':scope > .tiny-schema-toolbar');
            if (!toolbar || !root.querySelector(disclosures))
                return;
            const controls = document.createElement('div');
            controls.className = 'tiny-schema-controls';
            for (const [label, open] of [['Expand all', true], ['Collapse all', false]])
            {
                const button = document.createElement('button');
                button.type = 'button';
                button.textContent = label;
                button.addEventListener('click', () => {
                    root.querySelectorAll(disclosures).forEach(detail => {
                        detail.open = open;
                    });
                });
                controls.append(button);
            }
            toolbar.prepend(controls);
        });

        // Reveal targets before the browser follows a link, including a second
        // click on the same fragment after the reader collapsed its ancestors.
        document.addEventListener('click', event => {
            if (event.defaultPrevented || event.button !== 0 || event.ctrlKey || event.metaKey ||
                event.shiftKey || event.altKey || !(event.target instanceof Element))
                return;
            const anchor = event.target.closest('a[href]');
            if (!anchor)
                return;
            const url = new URL(anchor.href, document.baseURI);
            if (url.origin === location.origin && url.pathname === location.pathname &&
                url.search === location.search && url.hash)
            {
                reveal(url.hash);
                requestAnimationFrame(() => reveal(url.hash, true));
            }
        });
        window.addEventListener('hashchange', () => reveal(location.hash, true));
        reveal(location.hash, true);

        // Browser printing should include collapsed declarations as well.
        let printState = [];
        window.addEventListener('beforeprint', () => {
            printState = Array.from(
                document.querySelectorAll('.tiny-schema details'), detail => [detail, detail.open]);
            printState.forEach(([detail]) => {
                detail.open = true;
            });
        });
        window.addEventListener('afterprint', () => {
            printState.forEach(([detail, open]) => {
                detail.open = open;
            });
            printState = [];
        });
    }

    if (document.readyState === 'loading')
    {
        document.addEventListener('DOMContentLoaded', initialize, {once: true});
    }
    else
    {
        initialize();
    }
})();
