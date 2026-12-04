// The list of stored files on upload.html.
// It is read from the directory listing of /uploads/; the button of a file sends a DELETE.
(function () {
    "use strict";

    const store = "/uploads/";
    const list = document.getElementById("files");
    const result = document.getElementById("result");

    function showOnly(text) {
        const item = document.createElement("li");

        item.textContent = text;
        list.replaceChildren(item);
    }

    function removeFile(name, address) {
        fetch(address, {method: "DELETE"})
            .then(function (response) {
                result.textContent = "DELETE " + name + ": " + response.status + " " + response.statusText;
            })
            .catch(function (error) {
                result.textContent = "DELETE " + name + " failed: " + error.message;
            })
            .finally(refresh);
    }

    function fileItem(name, address) {
        const item = document.createElement("li");
        const link = document.createElement("a");
        const button = document.createElement("button");

        link.href = address;
        link.textContent = name;
        button.type = "button";
        button.textContent = "Delete";
        button.addEventListener("click", function () {
            removeFile(name, address);
        });
        item.append(link, button);
        return item;
    }

    // The listing is a page of links, one for each name. A directory ends with a slash.
    function filesOf(listing) {
        const links = new DOMParser().parseFromString(listing, "text/html").querySelectorAll("pre a");
        const items = [];

        links.forEach(function (link) {
            const address = link.getAttribute("href");

            if (!address.endsWith("/"))
                items.push(fileItem(link.textContent, store + address));
        });
        return items;
    }

    function refresh() {
        fetch(store, {cache: "no-store"})
            .then(function (response) {
                if (!response.ok)
                    throw new Error(response.status + " " + response.statusText);
                return response.text();
            })
            .then(function (listing) {
                const items = filesOf(listing);

                if (items.length === 0)
                    showOnly("No file is stored yet.");
                else
                    list.replaceChildren(...items);
            })
            .catch(function (error) {
                showOnly("The listing of " + store + " is not available: " + error.message + ".");
            });
    }

    // "pageshow" also comes when the browser shows the page again after "Back".
    window.addEventListener("pageshow", refresh);
})();
