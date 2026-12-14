# The suite's iCloud folder for a JUCE plugin's iPad app. enkerli-juce's
# EnkerliPlugin.cmake includes this file; Vane carries a byte-identical copy as
# cmake/SuiteICloud.cmake, since it doesn't use enkerli-juce.
#
# Each iPad app (not its AUv3) keeps the suite library in step with the
# suite's iCloud folder, so the Mac's plugins and the iPad share one library
# (music-suite docs/LIBRARY_SPEC.md §8). The app gets the iCloud entitlements and the
# Info.plist entries that show the folder as "MTILT Suite"; the plugin compiles
# SuiteLibraryCloud.mm (a copy in its Source/) and calls
# enkerliSuiteLibraryUseICloud() after useAppGroup(). The container has to be
# registered for the signing team (Apple developer account, Identifiers,
# iCloud Containers); -DENKERLI_ICLOUD_CONTAINER= (empty) builds without it.
set(ENKERLI_ICLOUD_CONTAINER "iCloud.com.enkerli.mtilt" CACHE STRING "iCloud container the suite's iPad apps keep the library in step with (empty: none)")

# Adds the suite's iCloud folder to an iPad app target that JUCE made: its
# entitlements and Info.plist, as JUCE wrote them at configure time, plus the
# iCloud keys, in copies beside them. (JUCE's own ICLOUD_PERMISSIONS_ENABLED
# names a container after each app's bundle id, not one the suite shares.)
function(enkerli_suite_icloud_app app)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" OR NOT ENKERLI_ICLOUD_CONTAINER OR NOT TARGET ${app})
        return()
    endif()
    set(_c "${ENKERLI_ICLOUD_CONTAINER}")
    get_target_property(_ent ${app} XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS)
    get_target_property(_plist ${app} MACOSX_BUNDLE_INFO_PLIST)
    set(_keys "\t<key>com.apple.developer.icloud-container-identifiers</key>\n\t<array>\n\t\t<string>${_c}</string>\n\t</array>\n\t<key>com.apple.developer.icloud-services</key>\n\t<array>\n\t\t<string>CloudDocuments</string>\n\t</array>\n\t<key>com.apple.developer.ubiquity-container-identifiers</key>\n\t<array>\n\t\t<string>${_c}</string>\n\t</array>\n")
    set(_info "\t<key>NSUbiquitousContainers</key>\n\t<dict>\n\t\t<key>${_c}</key>\n\t\t<dict>\n\t\t\t<key>NSUbiquitousContainerIsDocumentScopePublic</key>\n\t\t\t<true/>\n\t\t\t<key>NSUbiquitousContainerName</key>\n\t\t\t<string>MTILT Suite</string>\n\t\t\t<key>NSUbiquitousContainerSupportedFolderLevels</key>\n\t\t\t<string>Any</string>\n\t\t</dict>\n\t</dict>\n")
    foreach(_pair "_ent;_keys;CODE_SIGN_ENTITLEMENTS;entitlements" "_plist;_info;INFO_PLIST;Info.plist")
        list(GET _pair 0 _file_var)
        list(GET _pair 1 _add_var)
        list(GET _pair 2 _what)
        list(GET _pair 3 _ext)
        set(_file "${${_file_var}}")
        if(NOT _file OR NOT EXISTS "${_file}")
            message(WARNING "enkerli_suite_icloud_app: ${app} has no ${_ext} from JUCE to add iCloud to")
            continue()
        endif()
        file(READ "${_file}" _text)
        string(FIND "${_text}" "</dict>" _at REVERSE)
        if(_at LESS 0)
            message(WARNING "enkerli_suite_icloud_app: no </dict> in ${_file}")
            continue()
        endif()
        string(SUBSTRING "${_text}" 0 ${_at} _before)
        string(SUBSTRING "${_text}" ${_at} -1 _after)
        set(_out "${CMAKE_CURRENT_BINARY_DIR}/enkerli-icloud/${app}.${_ext}")
        file(WRITE "${_out}" "${_before}${${_add_var}}${_after}")
        if(_what STREQUAL "INFO_PLIST")
            set_target_properties(${app} PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${_out}")
        else()
            set_target_properties(${app} PROPERTIES XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${_out}")
        endif()
    endforeach()
endfunction()
